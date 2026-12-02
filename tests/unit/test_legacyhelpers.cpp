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

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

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
