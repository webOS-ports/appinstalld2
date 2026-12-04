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

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <vector>

#include <glib.h>

#include "base/Logging.h"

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
