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
/*
 * The helpers appinstalld runs over a legacy app after installing it
 * (luneos-app-permissions, luneos-legacy-html) are best effort: one that is
 * missing or fails must not stop anything, and the app's path reaches them as
 * one argument, never through a shell.
 */

#include "testfw.h"

#include "installer/LegacyAppHelpers.h"

#include <sys/stat.h>
#include <unistd.h>

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string tempDir()
{
    char templ[] = "/tmp/appinstalld-legacy-XXXXXX";
    char *dir = mkdtemp(templ);
    return dir ? std::string(dir) : std::string();
}

// A helper script that writes its arguments, one per line, to <dir>/args
// and exits with code.
std::string helper(const std::string &dir, int code)
{
    const std::string path = dir + "/helper-" + std::to_string(code);
    std::ofstream f(path.c_str());
    f << "#!/bin/sh\nfor a in \"$@\"; do printf '%s\\n' \"$a\"; done > '" << dir << "/args'\nexit " << code << "\n";
    f.close();
    chmod(path.c_str(), 0755);
    return path;
}

std::string readFile(const std::string &path)
{
    std::ifstream f(path.c_str());
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void cleanUp(const std::string &dir)
{
    for (const char *name : { "/args", "/helper-0", "/helper-3", "/killer" })
        unlink((dir + name).c_str());
    rmdir(dir.c_str());
}

} // namespace

TEST(legacyHelpers_missing_helper_is_skipped)
{
    CHECK(!LegacyAppHelpers::run("/nonexistent/luneos-helper", "TEST_FAIL", "/some/app"));
    CHECK(!LegacyAppHelpers::run(nullptr, "TEST_FAIL", "/some/app"));
}

TEST(legacyHelpers_helper_gets_the_app_path_as_one_argument)
{
    const std::string dir = tempDir();
    CHECK(!dir.empty());
    const std::string app = "/media/cryptofs/apps/usr/palm/applications/com.example.app with spaces;$(touch x)";
    CHECK(LegacyAppHelpers::run(helper(dir, 0).c_str(), "TEST_FAIL", app));
    CHECK(readFile(dir + "/args") == app + "\n");
    cleanUp(dir);
}

TEST(legacyHelpers_a_failing_helper_is_reported)
{
    const std::string dir = tempDir();
    CHECK(!dir.empty());
    CHECK(!LegacyAppHelpers::run(helper(dir, 3).c_str(), "TEST_FAIL", "/some/app"));
    CHECK(readFile(dir + "/args") == "/some/app\n");
    cleanUp(dir);
}

TEST(legacyHelpers_a_helper_killed_by_a_signal_is_reported)
{
    const std::string dir = tempDir();
    CHECK(!dir.empty());
    const std::string path = dir + "/killer";
    std::ofstream f(path.c_str());
    f << "#!/bin/sh\nkill -9 $$\n";
    f.close();
    chmod(path.c_str(), 0755);
    CHECK(!LegacyAppHelpers::run(path.c_str(), "TEST_FAIL", "/some/app"));
    cleanUp(dir);
}

namespace {

mode_t modeOf(const std::string &path)
{
    struct stat st;
    return 0 == lstat(path.c_str(), &st) ? (st.st_mode & 07777) : 0;
}

void writeFile(const std::string &path, mode_t mode)
{
    std::ofstream f(path.c_str());
    f << "ELF\n";
    f.close();
    chmod(path.c_str(), mode);
}

} // namespace

TEST(legacyHelpers_pdk_main_is_made_executable)
{
    const std::string dir = tempDir();
    CHECK(!dir.empty());
    writeFile(dir + "/game", 0644);
    CHECK(LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "game"));
    CHECK(modeOf(dir + "/game") == 0755);
    writeFile(dir + "/game2", 0600);
    CHECK(LegacyAppHelpers::makePdkMainExecutable(dir, "game", "game2"));
    CHECK(modeOf(dir + "/game2") == 0755);
    unlink((dir + "/game").c_str());
    unlink((dir + "/game2").c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_pdk_main_keeps_bits_and_drops_setid)
{
    const std::string dir = tempDir();
    writeFile(dir + "/game", 0664);
    chmod((dir + "/game").c_str(), 04664);
    CHECK(LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "game"));
    CHECK(modeOf(dir + "/game") == 0775);
    unlink((dir + "/game").c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_only_pdk_and_game_types)
{
    const std::string dir = tempDir();
    writeFile(dir + "/main", 0644);
    for (const char *type : { "web", "native", "qml", "", "PDK" })
        CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, type, "main"));
    CHECK(modeOf(dir + "/main") == 0644);
    unlink((dir + "/main").c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_pdk_main_must_stay_inside_the_app)
{
    const std::string dir = tempDir();
    const std::string outside = tempDir();
    writeFile(outside + "/victim", 0644);
    CHECK(0 == symlink((outside + "/victim").c_str(), (dir + "/link").c_str()));
    mkdir((dir + "/sub").c_str(), 0755);

    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "link"));
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", outside + "/victim"));
    const std::string up = "../" + outside.substr(outside.rfind('/') + 1) + "/victim";
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", up));
    CHECK(modeOf(outside + "/victim") == 0644);

    // not a regular file, missing, empty
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "sub"));
    CHECK(modeOf(dir + "/sub") == 0755);
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "missing"));
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", ""));
    // main is relative to the app, even when an absolute one would land inside it
    writeFile(dir + "/inside", 0644);
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", dir + "/inside"));
    CHECK(modeOf(dir + "/inside") == 0644);
    unlink((dir + "/inside").c_str());
    CHECK(!LegacyAppHelpers::makePdkMainExecutable(dir + "/nope", "pdk", "game"));

    unlink((dir + "/link").c_str());
    rmdir((dir + "/sub").c_str());
    rmdir(dir.c_str());
    unlink((outside + "/victim").c_str());
    rmdir(outside.c_str());
}

TEST(legacyHelpers_pdk_main_in_a_subfolder)
{
    const std::string dir = tempDir();
    mkdir((dir + "/bin").c_str(), 0755);
    writeFile(dir + "/bin/game", 0644);
    CHECK(LegacyAppHelpers::makePdkMainExecutable(dir, "pdk", "bin/game"));
    CHECK(modeOf(dir + "/bin/game") == 0755);
    unlink((dir + "/bin/game").c_str());
    rmdir((dir + "/bin").c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_versions_become_semantic)
{
    using LegacyAppHelpers::toSemanticVersion;
    CHECK(toSemanticVersion("20.1.00") == "20.1.0");
    CHECK(toSemanticVersion("2.0.01") == "2.0.1");
    CHECK(toSemanticVersion("1.4.0002") == "1.4.2");
    CHECK(toSemanticVersion("1.01.000") == "1.1.0");
    CHECK(toSemanticVersion("1.0") == "1.0.0");
    CHECK(toSemanticVersion("7") == "7.0.0");
    CHECK(toSemanticVersion("00.0.0") == "0.0.0");
    CHECK(toSemanticVersion("1.2.3") == "1.2.3");
    CHECK(toSemanticVersion("10.20.30") == "10.20.30");
}

TEST(legacyHelpers_other_versions_are_left_alone)
{
    using LegacyAppHelpers::toSemanticVersion;
    for (const char *v : { "", ".", "1.", ".1", "1..2", "1.2.3.4", "1.2.3-beta",
                           "1.2.3+build", "v1.2", "1.2a", "1.0.0.", " 1.0.0" })
        CHECK(toSemanticVersion(v) == v);
}

namespace {

void writeText(const std::string &path, const std::string &text)
{
    std::ofstream f(path.c_str());
    f << text;
}

const char *kBase = "option info_dir /var/lib/opkg/info\noption lock_file /var/lock/opkg";

} // namespace

TEST(legacyHelpers_opkg_conf_gains_the_system_arches_armv7_and_arm)
{
    const std::string dir = tempDir();
    writeText(dir + "/base", kBase);
    writeText(dir + "/arch", "arch all 1\narch any 6\narch noarch 11\narch aarch64 16\n"
                             "arch aarch64-halium 21\n\n# comment\narch aarch64 99\n");
    const std::string out = dir + "/out";
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/arch", out) == out);
    CHECK(readFile(out) == std::string(kBase) + "\narch all 1\narch any 6\narch noarch 11\n"
                           "arch aarch64 16\narch aarch64-halium 21\narch armv7 1\narch arm 1\n");
    CHECK(access((out + ".tmp").c_str(), F_OK) != 0);
    for (const char *n : { "/base", "/arch", "/out" })
        unlink((dir + n).c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_opkg_conf_adds_all_and_noarch_when_missing)
{
    const std::string dir = tempDir();
    writeText(dir + "/base", std::string(kBase) + "\n");
    writeText(dir + "/arch", "arch armv7 3\narch x86-64-v3 6");
    const std::string out = dir + "/out";
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/arch", out) == out);
    CHECK(readFile(out) == std::string(kBase) + "\narch armv7 3\narch x86-64-v3 6\n"
                           "arch all 1\narch noarch 1\narch arm 1\n");
    for (const char *n : { "/base", "/arch", "/out" })
        unlink((dir + n).c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_opkg_conf_is_kept_when_it_cannot_be_completed)
{
    const std::string dir = tempDir();
    const std::string out = dir + "/out";
    writeText(dir + "/arch", "arch aarch64 16\n");

    // the base names its own arches
    writeText(dir + "/own", std::string(kBase) + "\n  arch mine 5\n");
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/own", dir + "/arch", out) == dir + "/own");
    // no base, no arch.conf, an arch.conf without arch lines
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/none", dir + "/arch", out) == dir + "/none");
    writeText(dir + "/base", kBase);
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/none", out) == dir + "/base");
    writeText(dir + "/empty", "# nothing\narchitecture x\narch\n");
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/empty", out) == dir + "/base");
    CHECK(access(out.c_str(), F_OK) != 0);
    // nowhere to write
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/arch", dir + "/no/such/out") == dir + "/base");
    // the temporary file cannot be opened, though a rename would succeed
    mkdir((out + ".tmp").c_str(), 0755);
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/arch", out) == dir + "/base");
    CHECK(access(out.c_str(), F_OK) != 0);
    rmdir((out + ".tmp").c_str());
    // written, but it cannot take the output's place
    mkdir(out.c_str(), 0755);
    writeText(out + "/keep", "x");
    CHECK(LegacyAppHelpers::opkgConfWithArches(dir + "/base", dir + "/arch", out) == dir + "/base");
    CHECK(access((out + ".tmp").c_str(), F_OK) != 0);
    unlink((out + "/keep").c_str());
    rmdir(out.c_str());

    for (const char *n : { "/arch", "/own", "/base", "/empty" })
        unlink((dir + n).c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_application_id_follows_packageinfo_then_package_then_opkg_list)
{
    const std::string dir = tempDir();
    const std::string apps = dir + "/applications";
    mkdir(apps.c_str(), 0755);
    for (const char *a : { "/org.webosarchive.webcal.app", "/com.moresol.hd.marketpulse", "/plain.pkg" })
        mkdir((apps + a).c_str(), 0755);

    // packageinfo.json names the application (webCal Sync)
    CHECK(LegacyAppHelpers::applicationIdForPackage("org.webosarchive.webcal", "org.webosarchive.webcal.app",
                                                    apps, "") == "org.webosarchive.webcal.app");
    // the usual case: the application is named as its package
    CHECK(LegacyAppHelpers::applicationIdForPackage("plain.pkg", "", apps, "") == "plain.pkg");
    // a packageinfo "app" that was not installed does not win over the package's own folder
    CHECK(LegacyAppHelpers::applicationIdForPackage("plain.pkg", "not.installed", apps, "") == "plain.pkg");
    // no packageinfo.json: opkg's file list says where it went (Market Pulse HD)
    const std::string list = "/usr/palm/applications\t040755\n"
                             "/usr/palm/applications/com.moresol.hd.marketpulse/appinfo.json\t0100644\n"
                             "/usr/palm/applications/other.app/appinfo.json\t0100644\n";
    CHECK(LegacyAppHelpers::applicationIdForPackage("webosbuzz.com.moresol.hd.marketpulse", "", apps, list)
          == "com.moresol.hd.marketpulse");
    // a list without the leading slash, as older opkg wrote it
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "", apps,
                                                    "usr/palm/applications/plain.pkg/index.html\t0100644\n") == "plain.pkg");
    // nothing that exists: the package id, as before
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "y.app", apps,
                                                    "/usr/palm/applications/missing/a\t0100644\n") == "x.pkg");
    // names that would leave the applications folder are never taken
    mkdir((dir + "/escape").c_str(), 0755);
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "../escape", apps, "") == "x.pkg");
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "..", apps, "") == "x.pkg");
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "", apps,
                                                    "/usr/palm/applications/../escape/a\t0100644\n") == "x.pkg");
    // a file, not a folder
    writeText(apps + "/afile", "x");
    CHECK(LegacyAppHelpers::applicationIdForPackage("x.pkg", "afile", apps, "") == "x.pkg");

    unlink((apps + "/afile").c_str());
    for (const char *a : { "/org.webosarchive.webcal.app", "/com.moresol.hd.marketpulse", "/plain.pkg" })
        rmdir((apps + a).c_str());
    rmdir(apps.c_str());
    rmdir((dir + "/escape").c_str());
    rmdir(dir.c_str());
}

TEST(legacyHelpers_manifest_is_named_after_the_package_unless_it_has_services)
{
    // the manifest file is what install() loads and remove() drops, both by
    // the package's id: Market Pulse HD's application is com.moresol.hd.marketpulse
    CHECK(LegacyAppHelpers::manifestId("webosbuzz.com.moresol.hd.marketpulse", "", false)
          == "webosbuzz.com.moresol.hd.marketpulse");
    CHECK(LegacyAppHelpers::manifestId("plain.pkg", "plain.pkg", false) == "plain.pkg");
    // with services, packageinfo.json's id, as before (webCal Sync)
    CHECK(LegacyAppHelpers::manifestId("org.webosarchive.webcal", "org.webosarchive.webcal", true)
          == "org.webosarchive.webcal");
    CHECK(LegacyAppHelpers::manifestId("a.pkg", "b.pkg", true) == "b.pkg");
}

namespace {

const char kElf[] = "\x7f" "ELF\x01\x01\x01";

void writeBytes(const std::string &path, const std::string &bytes, mode_t mode)
{
    std::ofstream f(path.c_str(), std::ios::binary);
    f << bytes;
    f.close();
    chmod(path.c_str(), mode);
}

void removeTree(const std::string &path)
{
    const std::string cmd = "rm -rf '" + path + "'";
    CHECK(0 == system(cmd.c_str()));
}

// An ar archive of the members given, named as GNU ar names them (a "//"
// table for names over 15 bytes) or, with bsd, as BSD ar does ("#1/<len>").
std::string arArchive(const std::vector<std::pair<std::string, std::string>> &members, bool bsd)
{
    std::string table;
    for (const auto &m : members)
        if (!bsd && m.first.size() > 15)
            table += m.first + "/\n";
    std::string out = "!<arch>\n";
    auto header = [&out](const std::string &name, size_t size) {
        char h[128];
        snprintf(h, sizeof(h), "%-16s%-12s%-6s%-6s%-8s%-10zu`\n", name.c_str(), "0", "0", "0", "100644", size);
        out.append(h, 60);
    };
    auto pad = [&out](size_t size) { if (size & 1) out += '\n'; };
    if (!table.empty()) {
        header("//", table.size());
        out += table;
        pad(table.size());
    }
    size_t offset = 0;
    for (const auto &m : members) {
        if (bsd && m.first.size() > 15) {
            header("#1/" + std::to_string(m.first.size()), m.first.size() + m.second.size());
            out += m.first + m.second;
            pad(m.first.size() + m.second.size());
            continue;
        }
        if (m.first.size() > 15) {
            header("/" + std::to_string(offset), m.second.size());
            offset += m.first.size() + 2;
        } else {
            header(m.first + "/", m.second.size());
        }
        out += m.second;
        pad(m.second.size());
    }
    return out;
}

} // namespace

TEST(legacyHelpers_every_elf_of_a_pdk_title_is_made_executable)
{
    const std::string dir = tempDir();
    const std::string outside = tempDir();
    CHECK(0 == mkdir((dir + "/koreader").c_str(), 0755));
    CHECK(0 == mkdir((dir + "/koreader/libs").c_str(), 0755));
    writeBytes(dir + "/koreader/luajit", kElf, 0644);
    writeBytes(dir + "/koreader/libs/libz.so.1", kElf, 0600);
    writeBytes(dir + "/koreader/setid", kElf, 04644);
    writeBytes(dir + "/webos-launcher", kElf, 0755);              // already so
    writeBytes(dir + "/reader.lua", "-- not ELF\n", 0644);
    writeBytes(dir + "/start", "#!/bin/sh\n", 0644);              // a script stays as packaged
    writeBytes(dir + "/tiny", "\x7f" "EL", 0644);                 // too short to be ELF
    writeBytes(outside + "/victim", kElf, 0644);
    CHECK(0 == symlink((outside + "/victim").c_str(), (dir + "/link").c_str()));
    CHECK(0 == symlink(outside.c_str(), (dir + "/linkdir").c_str()));
    CHECK(0 == mkfifo((dir + "/fifo").c_str(), 0644));

    CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir, "pdk"), 3);
    CHECK(modeOf(dir + "/koreader/luajit") == 0755);
    CHECK(modeOf(dir + "/koreader/libs/libz.so.1") == 0755);
    CHECK(modeOf(dir + "/koreader/setid") == 0755);
    CHECK(modeOf(dir + "/webos-launcher") == 0755);
    CHECK(modeOf(dir + "/reader.lua") == 0644);
    CHECK(modeOf(dir + "/start") == 0644);
    CHECK(modeOf(dir + "/tiny") == 0644);
    CHECK(modeOf(outside + "/victim") == 0644);                  // links not followed
    CHECK(modeOf(dir + "/fifo") == 0644);                         // and never opened
    CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir, "game"), 0);   // nothing left to do

    removeTree(dir);
    removeTree(outside);
}

TEST(legacyHelpers_binaries_only_of_pdk_and_game_titles)
{
    const std::string dir = tempDir();
    writeBytes(dir + "/bin", kElf, 0644);
    for (const char *type : { "web", "native", "qml", "", "PDK" })
        CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir, type), 0);
    CHECK(modeOf(dir + "/bin") == 0644);
    CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir + "/missing", "pdk"), -1);
    CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir + "/bin", "pdk"), -1);   // not a folder
    CHECK(0 == symlink(dir.c_str(), (dir + "/self").c_str()));
    CHECK_EQ(LegacyAppHelpers::makePdkBinariesExecutable(dir + "/self", "pdk"), -1);  // nor a link to one
    CHECK(modeOf(dir + "/bin") == 0644);
    removeTree(dir);
}

TEST(legacyHelpers_ar_members_are_found_by_name)
{
    const std::string dir = tempDir();
    const std::string script = "#!/bin/sh\nmkdir -p /media/internal/warzone\n";   // even size
    for (bool bsd : { false, true }) {
        const std::string ipk = dir + (bsd ? "/bsd.ipk" : "/gnu.ipk");
        writeBytes(ipk, arArchive({ { "debian-binary", "2.0\n" },
                                    { "control.tar.gz", "odd" },          // padded
                                    { "data.tar.gz", "data" },
                                    { "pmPostInstall.script", script },
                                    { "pmPreRemove.script", "x" } }, bsd), 0644);
        std::string got;
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), 1);
        CHECK(got == script);
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPreRemove.script", got, 4096), 1);
        CHECK(got == "x");
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "control.tar.gz", got, 4096), 1);
        CHECK(got == "odd");
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "data.tar.gz", got, 4096), 1);
        CHECK(got == "data");
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPreInstall.script", got, 4096), 0);
        CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 10), -1);  // too large
    }
    removeTree(dir);
}

TEST(legacyHelpers_broken_archives_are_refused)
{
    const std::string dir = tempDir();
    const std::string good = arArchive({ { "control.tar.gz", "c" }, { "pmPostInstall.script", "s" } }, false);
    std::string got;
    const std::string ipk = dir + "/x.ipk";

    writeBytes(ipk, "not an archive at all", 0644);
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);
    CHECK_EQ(LegacyAppHelpers::readArMember(dir + "/missing.ipk", "pmPostInstall.script", got, 4096), -1);
    writeBytes(ipk, good.substr(0, good.size() - 30), 0644);                 // cut short
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);

    std::string badMagic8 = good;                                             // not "!<arch>"
    badMagic8[6] = 'X';
    writeBytes(ipk, badMagic8, 0644);
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);

    // the "//" table is the first member; its size, right but for what follows
    std::string badSize = good;
    const std::string tableSize = std::to_string(std::string("pmPostInstall.script/\n").size());
    badSize.replace(8 + 48, 10, (tableSize + "x         ").substr(0, 10));
    writeBytes(ipk, badSize, 0644);
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);

    std::string badMagic = good;                                              // header end
    badMagic[8 + 58] = '!';
    writeBytes(ipk, badMagic, 0644);
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);

    std::string badOffset = good;                                             // past the names
    const size_t at = badOffset.find("/0  ");
    CHECK(at != std::string::npos);
    badOffset.replace(at, 4, "/99 ");
    writeBytes(ipk, badOffset, 0644);
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), -1);

    writeBytes(ipk, "!<arch>\n", 0644);                                       // empty
    CHECK_EQ(LegacyAppHelpers::readArMember(ipk, "pmPostInstall.script", got, 4096), 0);
    removeTree(dir);
}

TEST(legacyHelpers_package_scripts_are_kept_owner_only)
{
    const std::string dir = tempDir();
    const std::string ipk = dir + "/wz.ipk";
    const std::string kept = dir + "/apps/.scripts/org.wz2100.warzone2100";
    writeBytes(ipk, arArchive({ { "control.tar.gz", "c" },
                                { "pmPostInstall.script", "post\n" },
                                { "pmPreInstall.script", "pre\n" } }, false), 0644);
    // an earlier version's pmPreRemove.script goes; this one has none
    CHECK(0 == system(("mkdir -p '" + kept + "'").c_str()));
    writeBytes(kept + "/pmPreRemove.script", "old\n", 0700);

    CHECK(LegacyAppHelpers::savePackageScripts(ipk, kept));
    CHECK(readFile(kept + "/pmPostInstall.script") == "post\n");
    CHECK(readFile(kept + "/pmPreInstall.script") == "pre\n");
    CHECK(modeOf(kept + "/pmPostInstall.script") == 0700);
    CHECK(modeOf(kept + "/pmPreRemove.script") == 0);

    // a package without scripts leaves none behind
    writeBytes(ipk, arArchive({ { "control.tar.gz", "c" } }, false), 0644);
    CHECK(LegacyAppHelpers::savePackageScripts(ipk, kept));
    CHECK(modeOf(kept + "/pmPostInstall.script") == 0);
    CHECK(modeOf(kept + "/pmPreInstall.script") == 0);

    // a kept script that is a link is replaced, its target untouched
    writeBytes(dir + "/target", "target\n", 0644);
    CHECK(0 == symlink((dir + "/target").c_str(), (kept + "/pmPostInstall.script").c_str()));
    writeBytes(ipk, arArchive({ { "pmPostInstall.script", "new\n" } }, false), 0644);
    CHECK(LegacyAppHelpers::savePackageScripts(ipk, kept));
    CHECK(readFile(dir + "/target") == "target\n");
    CHECK(readFile(kept + "/pmPostInstall.script") == "new\n");

    writeBytes(ipk, "garbage", 0644);
    CHECK(!LegacyAppHelpers::savePackageScripts(ipk, kept));
    removeTree(dir);
}

TEST(legacyHelpers_package_scripts_run_as_webos_ran_them)
{
    const std::string dir = tempDir();
    const std::string out = dir + "/out";
    const std::string script = dir + "/pmPostInstall.script";
    // not executable: run by /bin/sh all the same
    writeBytes(script, "#!/bin/sh\n{ pwd; echo \"$PWD\"; env | grep -v -E '^(PWD|PATH|SHLVL|_|OLDPWD)=' | wc -l; }"
                       " > '" + out + "'\n", 0600);
    setenv("APPINSTALLD_TEST_LEAK", "1", 1);
    CHECK(LegacyAppHelpers::runPackageScript(script, dir, "TEST_FAIL"));
    unsetenv("APPINSTALLD_TEST_LEAK");
    std::istringstream lines(readFile(out));
    std::string cwd, pwd, others;
    std::getline(lines, cwd);
    std::getline(lines, pwd);
    std::getline(lines, others);
    char real[PATH_MAX];
    CHECK(realpath(dir.c_str(), real) && cwd == real);
    CHECK(pwd == dir);
    CHECK(others.find_first_not_of(' ') != std::string::npos &&
          others.substr(others.find_first_not_of(' ')) == "0");              // nothing of ours

    CHECK(LegacyAppHelpers::runPackageScript(dir + "/pmPreRemove.script", dir, "TEST_FAIL"));  // none
    writeBytes(script, "exit 4\n", 0600);
    CHECK(!LegacyAppHelpers::runPackageScript(script, dir, "TEST_FAIL"));
    writeBytes(script, "kill -9 $$\n", 0600);
    CHECK(!LegacyAppHelpers::runPackageScript(script, dir, "TEST_FAIL"));
    CHECK(!LegacyAppHelpers::runPackageScript(dir, dir, "TEST_FAIL"));        // a folder
    writeBytes(script, "exit 0\n", 0600);
    CHECK(!LegacyAppHelpers::runPackageScript(script, dir + "/missing", "TEST_FAIL"));  // no cwd
    removeTree(dir);
}

TEST(legacyHelpers_scripts_dir_names_only_the_package)
{
    // where webOS kept them, and appinstalld's ApplicationInstallerUtility
    // still makes the folder
    CHECK(LegacyAppHelpers::packageScriptsDir("/media/cryptofs", "org.wz2100.warzone2100") ==
          "/media/cryptofs/apps/.scripts/org.wz2100.warzone2100");
    CHECK(LegacyAppHelpers::appsDir("/media/cryptofs") == "/media/cryptofs/apps");
    for (const char *bad : { "", "../etc", "a/b", ".hidden", "x..y" })
        CHECK(LegacyAppHelpers::packageScriptsDir("/media/cryptofs", bad).empty());
    CHECK(LegacyAppHelpers::packageScriptsDir("", "org.example").empty());
}
