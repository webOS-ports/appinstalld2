// Copyright (c) 2026 Herman van Hazendonk <github.com@herrie.org>
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// SPDX-License-Identifier: Apache-2.0
#include "LegacyAppHelpers.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <vector>

#include <glib.h>

#include "base/Logging.h"
#include "base/Utils.h"

namespace LegacyAppHelpers {

bool run(const char *helper, const char *msgId, const std::string &applicationPath)
{
    if (!helper || 0 != access(helper, X_OK)) {
        LOG_DEBUG("[LegacyAppHelpers] %s is not installed, skipping", helper ? helper : "(null)");
        return false;
    }

    gchar *argv[] = {
        const_cast<gchar *>(helper),
        const_cast<gchar *>(applicationPath.c_str()),
        nullptr
    };

    gint waitStatus = 0;
    GError *error = nullptr;

    if (!g_spawn_sync(nullptr, argv, nullptr,
                      (GSpawnFlags)(G_SPAWN_STDOUT_TO_DEV_NULL |
                                    G_SPAWN_STDERR_TO_DEV_NULL),
                      nullptr, nullptr, nullptr, nullptr,
                      &waitStatus, &error)) {
        LOG_WARNING(msgId, 1,
                    PMLOGKS("APP_PATH", applicationPath.c_str()),
                    "Failed to run %s: %s", helper,
                    error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }

    if (!g_spawn_check_wait_status(waitStatus, &error)) {
        LOG_WARNING(msgId, 1,
                    PMLOGKS("APP_PATH", applicationPath.c_str()),
                    "%s failed: %s", helper, error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }
    return true;
}

bool makePdkMainExecutable(const std::string &applicationPath,
                           const std::string &type, const std::string &main)
{
    if (type != "pdk" && type != "game")
        return false;
    if (main.empty() || main[0] == '/')
        return false;

    char base[PATH_MAX];
    char target[PATH_MAX];
    if (!realpath(applicationPath.c_str(), base))
        return false;
    const std::string full = applicationPath + "/" + main;
    if (!realpath(full.c_str(), target)) {
        LOG_DEBUG("[LegacyAppHelpers] main %s not found", full.c_str());
        return false;
    }
    // inside the application folder, through no symlink out of it
    const std::string root = std::string(base) + "/";
    if (std::string(target).compare(0, root.size(), root) != 0) {
        LOG_DEBUG("[LegacyAppHelpers] main %s is outside the application", full.c_str());
        return false;
    }

    const int fd = open(target, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = false;
    if (0 == fstat(fd, &st) && S_ISREG(st.st_mode)) {
        const mode_t mode = (st.st_mode & 0777) | 0755;
        ok = (0 == fchmod(fd, mode));
    }
    close(fd);
    return ok;
}

namespace {

//! How deep makePdkBinariesExecutable() goes into an application's folders.
const int kMaxDepth = 32;

bool isElf(int fd)
{
    unsigned char magic[4] = { 0, 0, 0, 0 };
    return pread(fd, magic, sizeof(magic), 0) == (ssize_t)sizeof(magic) &&
           magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

// The folder dirFd (taken over and closed here), on device dev: the number of
// ELF files made executable in it and below.
int executableElfIn(int dirFd, dev_t dev, int depth)
{
    DIR *dir = fdopendir(dirFd);
    if (!dir) {
        close(dirFd);
        return 0;
    }
    int changed = 0;
    while (const struct dirent *entry = readdir(dir)) {
        const char *name = entry->d_name;
        if (0 == strcmp(name, ".") || 0 == strcmp(name, ".."))
            continue;
        // only folders and regular files are opened: a device node or a fifo
        // the package made is never touched, and links not followed
        struct stat st;
        if (0 != fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != dev)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth >= kMaxDepth)
                continue;
            const int sub = openat(dirfd(dir), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub < 0)
                continue;
            struct stat again;
            if (0 != fstat(sub, &again) || again.st_dev != dev || again.st_ino != st.st_ino) {
                close(sub);
                continue;
            }
            changed += executableElfIn(sub, dev, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode))
            continue;
        const int fd = openat(dirfd(dir), name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd < 0)
            continue;
        struct stat now;
        if (0 == fstat(fd, &now) && S_ISREG(now.st_mode) && now.st_ino == st.st_ino && isElf(fd)) {
            const mode_t mode = (now.st_mode & 0777) | 0755;
            if (mode != (now.st_mode & 07777) && 0 == fchmod(fd, mode))
                ++changed;
        }
        close(fd);
    }
    closedir(dir);
    return changed;
}

//! The decimal number in field (no sign, at least one digit, then spaces), or -1.
long long arNumber(const char *field, size_t width)
{
    long long value = 0;
    size_t i = 0;
    for (; i < width && field[i] >= '0' && field[i] <= '9'; ++i) {
        if (value > (LLONG_MAX - 9) / 10)
            return -1;
        value = value * 10 + (field[i] - '0');
    }
    if (i == 0 || !std::all_of(field + i, field + width, [](char c) { return c == ' '; }))
        return -1;
    return value;
}

//! A script kept beside an ipk's archives is at most this large.
const size_t kMaxScriptSize = size_t{1024} * 1024;

} // namespace

int makePdkBinariesExecutable(const std::string &applicationPath, const std::string &type)
{
    if (type != "pdk" && type != "game")
        return 0;
    const int root = open(applicationPath.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root < 0)
        return -1;
    struct stat st;
    if (0 != fstat(root, &st)) {
        close(root);
        return -1;
    }
    const int changed = executableElfIn(root, st.st_dev, 0);
    if (changed > 0)
        LOG_DEBUG("[LegacyAppHelpers] %d binaries of %s made executable", changed, applicationPath.c_str());
    return changed;
}

const char * const kPreInstallScript = "pmPreInstall.script";
const char * const kPostInstallScript = "pmPostInstall.script";
const char * const kPreRemoveScript = "pmPreRemove.script";

int readArMember(const std::string &archivePath, const std::string &name,
                 std::string &contents, size_t maxSize)
{
    std::ifstream in(archivePath.c_str(), std::ios::binary);
    char magic[8];
    if (!in.read(magic, sizeof(magic)) || 0 != memcmp(magic, "!<arch>\n", sizeof(magic)))
        return -1;

    std::string longNames;
    for (;;) {
        char header[60];
        in.read(header, sizeof(header));
        if (in.gcount() == 0 && in.eof())
            return 0;
        if (in.gcount() != (std::streamsize)sizeof(header) || header[58] != '`' || header[59] != '\n')
            return -1;
        const long long size = arNumber(header + 48, 10);
        if (size < 0)
            return -1;

        std::string member(header, 16);
        member.erase(member.find_last_not_of(' ') + 1);
        long long dataSize = size;
        bool ordinary = true;
        if (member == "//") {                       // GNU: the long names
            if ((unsigned long long)size > kMaxScriptSize)
                return -1;
            longNames.assign((size_t)size, '\0');
            if (size > 0 && !in.read(&longNames[0], size))
                return -1;
            dataSize = 0;
            ordinary = false;
        } else if (member == "/" || member == "/SYM64/") {
            ordinary = false;                       // a symbol table
        } else if (member.size() > 1 && member[0] == '/') {
            const long long offset = arNumber(member.c_str() + 1, member.size() - 1);
            if (offset < 0 || (unsigned long long)offset >= longNames.size())
                return -1;
            const size_t end = longNames.find('\n', (size_t)offset);
            member = longNames.substr((size_t)offset, end == std::string::npos ? std::string::npos
                                                                                : end - (size_t)offset);
            if (!member.empty() && member.back() == '/')
                member.pop_back();
        } else if (member.compare(0, 3, "#1/") == 0) { // BSD: the name before the data
            const long long length = arNumber(member.c_str() + 3, member.size() - 3);
            if (length < 0 || length > size || length > 4096)
                return -1;
            member.assign((size_t)length, '\0');
            if (length > 0 && !in.read(&member[0], length))
                return -1;
            member.erase(member.find('\0') == std::string::npos ? member.size() : member.find('\0'));
            dataSize = size - length;
        } else if (!member.empty() && member.back() == '/') {
            member.pop_back();
        }

        if (ordinary && member == name) {
            if ((unsigned long long)dataSize > maxSize)
                return -1;
            contents.assign((size_t)dataSize, '\0');
            if (dataSize > 0 && !in.read(&contents[0], dataSize))
                return -1;
            return 1;
        }
        // members start on even offsets
        if (!in.seekg(dataSize + (size & 1), std::ios::cur))
            return -1;
    }
}

std::string appsDir(const std::string &installBase)
{
    return installBase + "/apps";
}

std::string packageScriptsDir(const std::string &installBase, const std::string &packageId)
{
    if (installBase.empty() || !Utils::isValidAppId(packageId))
        return std::string();
    return appsDir(installBase) + "/.scripts/" + packageId;
}

bool savePackageScripts(const std::string &ipkFile, const std::string &scriptsDir)
{
    const char * const scripts[] = { kPreInstallScript, kPostInstallScript, kPreRemoveScript };
    if (0 != g_mkdir_with_parents(scriptsDir.c_str(), 0700))
        return false;
    for (const char *script : scripts) {
        const std::string path = scriptsDir + "/" + script;
        if (0 != unlink(path.c_str()) && errno != ENOENT)
            return false;
    }
    for (const char *script : scripts) {
        std::string text;
        const int found = readArMember(ipkFile, script, text, kMaxScriptSize);
        if (found < 0) {
            LOG_DEBUG("[LegacyAppHelpers] %s: cannot read %s", ipkFile.c_str(), script);
            return false;
        }
        if (found == 0)
            continue;
        const std::string path = scriptsDir + "/" + script;
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0700);
        if (fd < 0)
            return false;
        bool ok = true;
        for (size_t done = 0; ok && done < text.size();) {
            const ssize_t n = write(fd, text.data() + done, text.size() - done);
            if (n < 0 && errno == EINTR)
                continue;
            ok = n > 0;
            if (ok)
                done += (size_t)n;
        }
        ok = (0 == close(fd)) && ok;
        if (!ok) {
            unlink(path.c_str());
            return false;
        }
        LOG_DEBUG("[LegacyAppHelpers] kept %s of %s", script, ipkFile.c_str());
    }
    return true;
}

bool runPackageScript(const std::string &script, const std::string &cwd, const char *msgId)
{
    struct stat st;
    if (0 != lstat(script.c_str(), &st))
        return errno == ENOENT;
    if (!S_ISREG(st.st_mode)) {
        LOG_WARNING(msgId, 1, PMLOGKS("SCRIPT", script.c_str()), "Not a script, not run");
        return false;
    }

    const std::string pwd = "PWD=" + cwd;
    gchar *argv[] = {
        const_cast<gchar *>("/bin/sh"),
        const_cast<gchar *>(script.c_str()),
        nullptr
    };
    gchar *envp[] = {
        const_cast<gchar *>(pwd.c_str()),
        const_cast<gchar *>("PATH=/usr/sbin:/usr/bin:/sbin:/bin"),
        nullptr
    };
    gint waitStatus = 0;
    GError *error = nullptr;
    if (!g_spawn_sync(cwd.c_str(), argv, envp,
                      (GSpawnFlags)(G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL),
                      nullptr, nullptr, nullptr, nullptr, &waitStatus, &error)) {
        LOG_WARNING(msgId, 1, PMLOGKS("SCRIPT", script.c_str()),
                    "Failed to run: %s", error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }
    if (!g_spawn_check_wait_status(waitStatus, &error)) {
        LOG_WARNING(msgId, 1, PMLOGKS("SCRIPT", script.c_str()),
                    "Failed: %s", error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }
    LOG_DEBUG("[LegacyAppHelpers] ran %s", script.c_str());
    return true;
}

std::string toSemanticVersion(const std::string &version)
{
    std::string parts[3];
    size_t count = 0;
    size_t start = 0;
    while (true) {
        const size_t dot = version.find('.', start);
        const std::string part = version.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (part.empty() || count == 3 || part.find_first_not_of("0123456789") != std::string::npos)
            return version;
        const size_t nonZero = part.find_first_not_of('0');
        parts[count++] = (nonZero == std::string::npos) ? "0" : part.substr(nonZero);
        if (dot == std::string::npos)
            break;
        start = dot + 1;
    }
    for (size_t i = count; i < 3; ++i)
        parts[i] = "0";
    return parts[0] + "." + parts[1] + "." + parts[2];
}

namespace {

//! The architecture an opkg "arch <name> <priority>" line names, or "".
std::string archName(const std::string &line)
{
    std::istringstream words(line);
    std::string keyword, name;
    if (!(words >> keyword) || keyword != "arch" || !(words >> name))
        return std::string();
    return name;
}

bool readFile(const std::string &path, std::string &out)
{
    std::ifstream file(path.c_str());
    if (!file.good())
        return false;
    std::stringstream ss;
    ss << file.rdbuf();
    out = ss.str();
    return !file.bad();
}

} // namespace

std::string opkgConfWithArches(const std::string &baseConf, const std::string &archConf,
                               const std::string &outPath)
{
    std::string base, arches;
    if (!readFile(baseConf, base) || !readFile(archConf, arches))
        return baseConf;

    std::istringstream baseLines(base);
    std::string line;
    while (std::getline(baseLines, line)) {
        if (!archName(line).empty())
            return baseConf;
    }

    std::string conf = base;
    if (!conf.empty() && conf[conf.size() - 1] != '\n')
        conf += '\n';
    std::set<std::string> named;
    std::istringstream archLines(arches);
    while (std::getline(archLines, line)) {
        const std::string name = archName(line);
        if (name.empty() || !named.insert(name).second)
            continue;
        conf += line + '\n';
    }
    if (named.empty())
        return baseConf;
    for (const char *name : { "all", "noarch", "armv7", "arm" }) {
        if (named.insert(name).second)
            conf += std::string("arch ") + name + " 1\n";
    }

    const std::string tmp = outPath + ".tmp";
    {
        std::ofstream out(tmp.c_str(), std::ios::trunc);
        out << conf;
        out.close();
        if (out.fail()) {
            unlink(tmp.c_str());
            return baseConf;
        }
    }
    if (0 != rename(tmp.c_str(), outPath.c_str())) {
        unlink(tmp.c_str());
        return baseConf;
    }
    return outPath;
}

static bool isPlainName(const std::string &name)
{
    return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos;
}

static bool isDirectory(const std::string &path)
{
    struct stat st;
    return 0 == stat(path.c_str(), &st) && S_ISDIR(st.st_mode);
}

std::string applicationIdForPackage(const std::string &packageId,
                                    const std::string &packageInfoApp,
                                    const std::string &applicationsDir,
                                    const std::string &opkgList)
{
    std::vector<std::string> candidates { packageInfoApp, packageId };

    // opkg lists each file as "<path>\t<mode>", the path absolute
    static const std::string prefix = "/usr/palm/applications/";
    std::istringstream lines(opkgList);
    std::string line;
    while (std::getline(lines, line)) {
        std::string path = line.substr(0, line.find('\t'));
        if (path.compare(0, 1, "/") != 0)
            path = "/" + path;
        if (path.compare(0, prefix.size(), prefix) != 0)
            continue;
        const std::string rest = path.substr(prefix.size());
        const std::string::size_type slash = rest.find('/');
        if (slash == std::string::npos)
            continue;
        candidates.push_back(rest.substr(0, slash));
        break;
    }

    for (const std::string &id : candidates) {
        if (isPlainName(id) && isDirectory(applicationsDir + "/" + id))
            return id;
    }
    return packageId;
}

std::string manifestId(const std::string &packageId,
                       const std::string &packageInfoId,
                       bool hasServices)
{
    return hasServices ? packageInfoId : packageId;
}

} // namespace LegacyAppHelpers
