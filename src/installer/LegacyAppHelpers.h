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

#include <cstddef>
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
 * Make every ELF file of a legacy PDK title executable.
 *
 * Palm's packager gave each file 0644 unless the app's package.properties
 * named it under "filemode.755", and webOS installed the modes as packaged.
 * Many packages repacked since have lost them: KOReader's launcher starts
 * ./luajit, shipped 0644. Every regular file under applicationPath whose
 * first bytes are an ELF header gains 0755, as makePdkMainExecutable() gives
 * the main binary; set-id bits are dropped. Links are not followed, and no
 * other mount is entered.
 *
 * Only for type "pdk" or "game". Best effort, as run().
 *
 * @return the number of files whose mode was changed, or -1 when the folder
 *         could not be walked.
 */
int makePdkBinariesExecutable(const std::string &applicationPath, const std::string &type);

/**
 * The scripts a webOS package may carry beside control.tar.gz and data.tar.gz,
 * which webOS 3.0.5 ran as root: pmPreInstall.script before the package's
 * files were installed, pmPostInstall.script after, pmPreRemove.script before
 * they were removed (Warzone 2100's moves its data to /media/internal).
 */
extern const char * const kPreInstallScript;
extern const char * const kPostInstallScript;
extern const char * const kPreRemoveScript;

/**
 * The contents of the member called name of the ar archive at archivePath (an
 * ipk), into contents. GNU long names ("//" table), BSD ones ("#1/<len>") and
 * short ones are understood. A member larger than maxSize is not read.
 *
 * @return 1 when found and read, 0 when the archive has no such member,
 *         -1 when it cannot be read, is not an ar archive or the member is
 *         too large.
 */
int readArMember(const std::string &archivePath, const std::string &name,
                 std::string &contents, size_t maxSize);

/**
 * The folder webOS installed packages into and ran their scripts in:
 * <installBase>/apps, installBase as appinstalld's Settings give it
 * (/media/cryptofs), under which every install path starts with "/apps".
 */
std::string appsDir(const std::string &installBase);

/**
 * Where a package's scripts are kept: <appsDir>/.scripts/<packageId>, as on
 * webOS (/media/cryptofs/apps/.scripts/<package>). "" when packageId is not a
 * valid id, so that it names no other folder.
 */
std::string packageScriptsDir(const std::string &installBase, const std::string &packageId);

/**
 * Keep the package's scripts in scriptsDir, as webOS kept them in
 * <install base>/.scripts/<package>: the folder is emptied of any earlier
 * version's scripts, then each of the three the ipk carries is written there,
 * owner-only. A script over 1 MiB is not kept.
 *
 * @return true when the ipk was read (whether it carries scripts or not).
 */
bool savePackageScripts(const std::string &ipkFile, const std::string &scriptsDir);

/**
 * Run a package script kept by savePackageScripts(), as webOS did: by /bin/sh,
 * in cwd, with only PWD and PATH in its environment, its output discarded.
 * A script that is not there is nothing to run. A failure is logged under
 * msgId and stops nothing, as on webOS.
 *
 * @return true when there was no script, or it exited 0.
 */
bool runPackageScript(const std::string &script, const std::string &cwd, const char *msgId);

/**
 * The id of the application a package installed, which names its folder under
 * applicationsDir.
 *
 * webOS packages may name their application differently from themselves:
 * webCal Sync's package org.webosarchive.webcal installs the application
 * org.webosarchive.webcal.app (its packageinfo.json says so in "app"), and
 * Market Pulse HD's revived package webosbuzz.com.moresol.hd.marketpulse
 * installs com.moresol.hd.marketpulse with no packageinfo.json at all.
 *
 * In order: packageInfoApp; packageId; the first folder under
 * usr/palm/applications/ in opkgList, the package's file list as opkg wrote
 * it (info/<package>.list). The first that is a plain name (no '/', not "."
 * or "..") and a folder in applicationsDir wins. packageId when none is.
 */
std::string applicationIdForPackage(const std::string &packageId,
                                    const std::string &packageInfoApp,
                                    const std::string &applicationsDir,
                                    const std::string &opkgList);

/**
 * The id of the package's luna manifest, which also names its file in
 * manifests.d. install() asks ls-hubd to load, and remove() to drop,
 * "<packageId>.json", so with no services it is the package's id even when
 * the application is named otherwise; with services, packageinfo.json's id,
 * as before.
 */
std::string manifestId(const std::string &packageId,
                       const std::string &packageInfoId,
                       bool hasServices);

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

/**
 * The opkg configuration appinstalld should hand to opkg.
 *
 * opkg, given a configuration with -f, reads no other file, so it never sees
 * /etc/opkg/arch.conf, where the image lists the architectures this system
 * installs. A configuration without "arch" lines then gets opkg's built-in
 * default: all, noarch and the CPU opkg was configured for, which on LuneOS
 * images is the build host (x86_64). An aarch64 ipk is refused, and so is a
 * legacy webOS "armv7" or "arm" one (a PDK title, which pdk-run runs on any
 * machine; Half-Life for the TouchPad is "arm").
 *
 * When baseConf has no "arch" line of its own, write outPath: baseConf, then
 * the "arch" lines of archConf, then whichever of all, noarch, armv7 and arm
 * they lack (priority 1). Return outPath. Return baseConf, writing nothing, when
 * baseConf has arch lines or cannot be read, when archConf has none or cannot
 * be read, or when outPath cannot be written.
 */
std::string opkgConfWithArches(const std::string &baseConf, const std::string &archConf,
                               const std::string &outPath);

} // namespace LegacyAppHelpers

#endif // LEGACYAPPHELPERS_H
