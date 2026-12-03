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
#ifndef LEGACYAPPHELPERS_H
#define LEGACYAPPHELPERS_H

#include <string>

namespace LegacyAppHelpers {

/**
 * Run one of the helpers that adapt a legacy webOS application, as installed,
 * to this system: "helper <applicationPath>", without a shell, its output
 * discarded. A failure is logged under msgId.
 *
 * Best effort: the caller's installation carries on whatever happens. A
 * helper that is not installed is skipped.
 *
 * @return true when the helper ran and exited 0.
 */
bool run(const char *helper, const char *msgId, const std::string &applicationPath);

/**
 * Make a legacy PDK title's main binary executable, as webOS ran it.
 *
 * webOS packages for "pdk" and "game" apps mostly ship their binary without
 * its executable bit, so it can only be started through the loader, and an
 * engine that finds its data from /proc/self/exe then looks beside the loader.
 *
 * Only for type "pdk" or "game", and only a regular file named by a relative
 * main that resolves inside applicationPath; it gains 0755 and keeps any other
 * permission bits it had, set-id bits excepted. Best effort, as run().
 *
 * @return true when the binary was made executable (or already was).
 */
bool makePdkMainExecutable(const std::string &applicationPath,
                           const std::string &type, const std::string &main);

/**
 * The version ls-hubd accepts in a manifest for an app's own version.
 *
 * ls-hubd reads the manifest's version as a semantic version, MAJOR.MINOR.PATCH
 * without leading zeros, and refuses the manifest otherwise; webOS 1.x-3.x had
 * no such rule, and apps shipped "20.1.00", "1.4.0002" or "1.0". A version of
 * one to three purely numeric parts is rewritten in that form ("20.1.0",
 * "1.4.2", "1.0.0"); any other version is returned unchanged.
 */
std::string toSemanticVersion(const std::string &version);

} // namespace LegacyAppHelpers

#endif // LEGACYAPPHELPERS_H
