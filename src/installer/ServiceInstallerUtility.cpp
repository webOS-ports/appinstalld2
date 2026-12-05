// Copyright (c) 2013-2025 LG Electronics, Inc.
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

#include <boost/algorithm/string/predicate.hpp>
#include <fstream>
#include <iostream>
#include <sstream>
#include <unistd.h>

#include <glib.h>

#include "webospaths.h"
#include "AppInfo.h"
#include "base/CallChain.h"
#include "base/JUtil.h"
#include "base/Logging.h"
#include "base/Utils.h"
#include "base/System.h"
#include "installer/CallChainEventHandler.h"
#include "PackageInfo.h"
#include "ServiceInfo.h"
#include "ServiceInstallerUtility.h"
#include "settings/Settings.h"
#include "Manifest.h"
#include "LegacyAppHelpers.h"
#include "PermissionFilter.h"
#include "RoleGenerator.h"

using namespace std::placeholders;

//! Path of the helper that derives "requiredPermissions" for legacy apps.
static const char * const kRequiredPermissionsHelper =
    WEBOS_INSTALL_BINDIR "/luneos-app-permissions";

//! Path of the helper that rewrites legacy apps' HTML for a modern browser.
static const char * const kLegacyHtmlHelper =
    WEBOS_INSTALL_BINDIR "/luneos-legacy-html";

/**
 * Legacy ipks predate "requiredPermissions" in appinfo.json, so the permission
 * file generated below would grant them nothing and every luna:// call they
 * make would be denied. Give the helper a chance to work out which access
 * control groups the application actually uses and write them into its
 * appinfo.json, before we read it.
 */
static void fillMissingRequiredPermissions(const std::string &applicationPath)
{
    LegacyAppHelpers::run(kRequiredPermissionsHelper, MSGID_REQUIRED_PERMISSIONS_FAIL, applicationPath);
}

/**
 * webOS 1.x-3.x WebKit accepted <script src="..." />; an HTML parser takes the
 * rest of the page as that script's text, and the app comes up empty. Have the
 * helper close those tags in the application's HTML.
 */
static void fixLegacyHtml(const std::string &applicationPath)
{
    LegacyAppHelpers::run(kLegacyHtmlHelper, MSGID_LEGACY_HTML_FAIL, applicationPath);
}

bool ServiceInstallerUtility::install(std::string appId,
                                      std::string installBasePath,
                                      const PathInfo &pathInfo,
                                      std::function<void(bool, std::string)> onComplete,
                                      bool isUpdate)
{
    // appId is the package's id; its application may be named otherwise
    std::string packagePath = installBasePath + Settings::instance().getPackageinstallPath() + "/" + appId;
    LOG_DEBUG("[ServiceInstallerUtility::install]  packagePath : %s", packagePath.c_str());
    PackageInfo packageInfo(packagePath);
    const std::string applicationsDir = installBasePath + Settings::instance().getApplicationInstallPath();
    std::string opkgList;
    {
        std::ifstream list(installBasePath + Settings::instance().getOpkgInfoPath() + "/" + appId + ".list");
        std::ostringstream text;
        text << list.rdbuf();
        opkgList = text.str();
    }
    const std::string applicationId = LegacyAppHelpers::applicationIdForPackage(
        appId, packageInfo.isLoaded() ? packageInfo.getApp() : std::string(), applicationsDir, opkgList);
    if (applicationId != appId)
        LOG_DEBUG("[ServiceInstallerUtility::install] package %s installs application %s", appId.c_str(), applicationId.c_str());
    std::string applicationPath = applicationsDir + "/" + applicationId;
    fillMissingRequiredPermissions(applicationPath);
    fixLegacyHtml(applicationPath);
    AppInfo appInfo(std::move(applicationPath));
    if (!appInfo.isLoaded()) {
        Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Cannot find appinfo.json");});
        return false;
    }
    // A PDK title is run as its own executable, so that /proc/self/exe names
    // it; its package rarely sets the bit.
    LegacyAppHelpers::makePdkMainExecutable(appInfo.getPath(), appInfo.getType(), appInfo.getMain(false));
    // and so are the other programs it starts, which repacked ipks have lost
    // the bit of (KOReader's luajit)
    LegacyAppHelpers::makePdkBinariesExecutable(appInfo.getPath(), appInfo.getType());
    // webOS ran the package's pmPostInstall.script as root once its files
    // were in place (Warzone 2100 moves its data to /media/internal)
    {
        const std::string scriptsDir = LegacyAppHelpers::packageScriptsDir(installBasePath, appId);
        if (!scriptsDir.empty())
            LegacyAppHelpers::runPackageScript(scriptsDir + "/" + LegacyAppHelpers::kPostInstallScript,
                                               LegacyAppHelpers::appsDir(installBasePath),
                                               MSGID_PACKAGE_SCRIPT_FAIL);
    }

    std::vector<std::string> serviceLists;

    if (packageInfo.isLoaded())
        packageInfo.getServices(serviceLists);

    // generate Manifest file
    if (!ServiceInstallerUtility::generateManifestFile(pathInfo, installBasePath, appId, packageInfo, appInfo)) {
        Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Failed to generate Manifest file");});
        return false;
    }

    // generate service files
    for (auto iter = serviceLists.begin(); iter != serviceLists.end(); ++iter) {

        // service names come from the package's own packageinfo.json:
        // never let them escape the services directory, and never let them
        // name another package's service (the permission file grants
        // "<name>.group" for each of them)
        if (!Utils::isValidAppId(*iter) ||
            !boost::starts_with(*iter, appId + std::string("."))) {
            LOG_WARNING(MSGID_WRONG_SERVICEID, 2,
                        PMLOGKS("SERVICE_ID", (*iter).c_str()),
                        PMLOGKS("APP_ID", appId.c_str()),
                        "Invalid service name in package info");
            Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Invalid service name in package info");});
            return false;
        }

        std::string servicePath = installBasePath + Settings::instance().getServiceinstallPath() + "/" + (*iter);
        LOG_DEBUG("[ServiceInstallerUtility::install]  servicePath: %s ",servicePath.c_str());
        ServiceInfo serviceInfo(std::move(servicePath));

        serviceInfo.applyRootPath(pathInfo.root);
        if (serviceInfo.getType() == "native") {
            if (!pathInfo.verified)
                serviceInfo.applyJailer(ServiceInfo::JAILER_DEV);
        }

        if (!boost::starts_with(serviceInfo.getId(), appId + std::string(".")) ||
            !Utils::isValidAppId(serviceInfo.getId())) {
            LOG_WARNING(MSGID_WRONG_SERVICEID, 2,
                        PMLOGKS("SERVICE_ID", serviceInfo.getId().c_str()),
                        PMLOGKS("APP_ID", appId.c_str()),
                        "Service id should start with app id");
          Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Service id should start with app id");});
          return false;
        }

        if (!generateFilesForService(pathInfo, serviceInfo, appInfo)) {
          Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Failed to generate service files");});
          return false;
        }
    }

    // native app has default role file
    if (appInfo.isNative()) {
        if (!generateRoleFileForNativeApp(pathInfo.roled, appInfo.getId(), appInfo.getMain(true)) ||
            !generatePermissionFileForNativeApp(pathInfo.permissiond, pathInfo.verified, appInfo, serviceLists)) {
          Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Failed to generate role and permission file for Native application");});
          return false;
        }
    } else if (appInfo.isWeb() || appInfo.isQml()) {
        // Web/Qml applications should have role file too
        if (!generateRoleFileForWebApp(pathInfo.roled, appInfo.getId()) ||
            !generatePermissionFileForWebApp(pathInfo.permissiond, pathInfo.verified, appInfo, serviceLists)) {
          Utils::async([onComplete = std::move(onComplete)]() {onComplete(false, "Failed to generate role and permission file for Web application");});
          return false;
        }
    }

    // tell the hub there's a new service in town
    CallChain& callchain = CallChain::acquire(std::bind(&ServiceInstallerUtility::onUpdateManifest,
                                                        _1, _2, onComplete));

    if (isUpdate) {
        auto removeItemAppInfo =
            std::make_shared<CallChainEventHandler::UpdateManifest>("com.webos.appInstallService",
                                                                    false,
                                                                    adjustLunaDirForManifest(pathInfo.root, pathInfo.manifestsd),
                                                                    pathInfo.root,
                                                                    appId);
        callchain.add(removeItemAppInfo);
    }

    auto addItemAppInfo = std::make_shared<CallChainEventHandler::UpdateManifest>("com.webos.appInstallService",
                                                                                  true,
                                                                                  adjustLunaDirForManifest(pathInfo.root, pathInfo.manifestsd),
                                                                                  pathInfo.root,
                                                                                  appId);
    callchain.add(addItemAppInfo);

    if (!callchain.run())
        return false;

    return true;
}

bool ServiceInstallerUtility::onUpdateManifest(pbnjson::JValue result,
                                               void *user_data,
                                               std::function<void(bool, std::string)> onComplete)
{
    bool returnValue = result["returnValue"].asBool();

    if (!returnValue) {
        std::string errorText = result["errorText"].asString();
        onComplete(false, std::move(errorText));
        return false;
    }
    onComplete(true, "success");

    return true;
}

bool ServiceInstallerUtility::onRemoveManifest(pbnjson::JValue result,
                                               void *user_data,
                                               const std::string &appId,
                                               const PathInfos &pathInfos,
                                               std::function<void(bool, std::string)> onComplete)
{
    for (const auto &pathInfo : pathInfos)
        removeOne(appId, pathInfo);

    // always true
    onComplete(true, "success");

    return true;
}

bool ServiceInstallerUtility::remove(std::string appId,
                                     const PathInfos &pathInfos,
                                     std::function<void(bool, std::string)> onComplete)
{
    CallChain& callchain = CallChain::acquire(std::bind(&ServiceInstallerUtility::onRemoveManifest,
                                                        _1, _2, appId, pathInfos, onComplete));

    for (const auto &pathInfo : pathInfos) {
        auto itemAppInfo =
            std::make_shared<CallChainEventHandler::UpdateManifest>("com.webos.appInstallService", false,
                                                                    adjustLunaDirForManifest(pathInfo.root, pathInfo.manifestsd),
                                                                    pathInfo.root,
                                                                    appId);
        callchain.add(itemAppInfo);
    }

    // tell the hub there's a new service in town
    if (!callchain.run())
        return false;

    return true;
}

bool ServiceInstallerUtility::removeOne(const std::string &appId, const PathInfo &pathInfo)
{
    std::string manifestPath = pathInfo.manifestsd + "/" + appId + ".json";

    LOG_DEBUG("[ServiceInstallerUtility] remove luna manifest file : %s", manifestPath.c_str());

    Manifest manifest(manifestPath);
    if (!manifest.isLoaded())
        return false;

    std::vector<std::string> paths;
    manifest.getPaths(paths);

    // Remove files
    std::string path;
    for (auto it = paths.begin(); it != paths.end(); ++it) {
        if (!((*it).empty()) && (*it)[0] == '/')
            path = *it;
        else
            path = pathInfo.root + "/" + *it;
        LOG_DEBUG("[ServiceInstallerUtility] remove luna service file : %s", path.c_str());

        Utils::remove_file(path);
    }

    // Remove manifest file
    Utils::remove_file(manifestPath);

    return true;
}

bool ServiceInstallerUtility::generateFilesForService(const PathInfo &pathInfo,
                                                      const ServiceInfo &servicesInfo,
                                                      const AppInfo &appInfo)
{
    return (generateRoleFileForService(pathInfo.roled, servicesInfo, appInfo) &&
            generatePermissionFileForService(pathInfo.permissiond, pathInfo.verified, servicesInfo, appInfo) &&
            generateAPIPermissionsFileForService(pathInfo, servicesInfo, appInfo) &&
            generateGroupFileForService(pathInfo, servicesInfo, appInfo) &&
            generateServiceFile(pathInfo.serviced, servicesInfo, appInfo));
}

bool ServiceInstallerUtility::generateRoleFile(std::string path, bool isPublic, const ServiceInfo &servicesInfo)
{
    if (!Utils::make_dir(path))
        return false;

    std::string templatePath;

    if (servicesInfo.getType() == "ndk")
        templatePath = Settings::instance().getRoleTemplatePathNDK();
    else
        return false; // invalid type!! Use generateUnifiedAppRoleFile instead

    if (isPublic)
        templatePath += ".pub";
    else
        templatePath += ".prv";

    std::string filename = path + "/" + servicesInfo.getId() + ".json";

    // remove exist file
    Utils::remove_file(filename);

    // generate new one
    LOG_DEBUG("[ServiceInstallerUtility] generateRoleFile : filename - %s", filename.c_str());
    return RoleGenerator::generate(std::move(templatePath), std::move(filename), servicesInfo.getId(), servicesInfo.getExec(true));
}

bool ServiceInstallerUtility::generateUnifiedAppRoleFile(const std::string &path,
                                                         const std::string &templatePath,
                                                         const std::string &fileName,
                                                         const std::string &id,
                                                         const std::string &exec)
{
    if (!Utils::make_dir(path))
        return false;

    // Prepare role file for "id" with
    //  "appId": id
    //  "allowedNames": id + mask according to template
    std::string fullName = path + std::string("/") + fileName;

    // remove exist file
    Utils::remove_file(fullName);

    // generate new one
    LOG_DEBUG("[ServiceInstallerUtility] generateUnifiedAppRoleFile : filename - %s", fullName.c_str());
    return RoleGenerator::generate(templatePath, std::move(fullName), id, exec);
}

bool ServiceInstallerUtility::generateRoleFileForWebApp(const std::string &path,
                                                        const std::string &appId)
{
    return generateUnifiedAppRoleFile(path,
                                      Settings::instance().getRoleTemplatePathWebApp(),
                                      Settings::instance().getLunaUnifiedAppJsonFileName(appId),
                                      appId,
                                      "");
}

bool ServiceInstallerUtility::generateRoleFileForNativeApp(const std::string& path,
                                                           const std::string& appId,
                                                           const std::string& exec)
{
    return generateUnifiedAppRoleFile(path,
                                      Settings::instance().getRoleTemplatePathNativeApp(),
                                      Settings::instance().getLunaUnifiedAppJsonFileName(appId),
                                      appId+"*",
                                      exec);
}

bool ServiceInstallerUtility::generateRoleFileForService(const std::string &path,
                                                         const ServiceInfo &servicesInfo,
                                                         const AppInfo &appInfo)
{
    std::string templatePath;
    if (servicesInfo.getType() == "native")
        templatePath = Settings::instance().getRoleTemplatePathNativeService();
    else
        templatePath = Settings::instance().getRoleTemplatePathJSService();

    return generateUnifiedAppRoleFile(path,
                                      templatePath,
                                      Settings::instance().getLunaUnifiedServiceJsonFileName(servicesInfo.getId()),
                                      servicesInfo.getId(),
                                      servicesInfo.getExec(true));
}

bool ServiceInstallerUtility::generateUnifiedAppPermissionsFile(const std::string &path,
                                                                bool verified,
                                                                const std::string &fileName,
                                                                const AppInfo &appInfo,
                                                                const std::string &id,
                                                                const std::string &allowedMask,
                                                                const std::vector<std::string> &requiredServices)
{
    if (!Utils::make_dir(path))
        return false;

    // Prepare permissions file fileName for service name "id" with "allowedMask"
    std::ofstream ofs { path + ("/" + fileName) };
    if (!ofs)
        return false;

    using namespace pbnjson;

    JValue groups = Array();

    std::vector<std::string> requested;
    if (PermissionFilter::requestedGroups(appInfo.getRequiredPermissions(), requested)) {
        // The application wrote requiredPermissions itself: keep only what a
        // third-party application may hold. "verified" only says where the
        // package was installed (internal or developer), not that anybody
        // vouched for it, so it changes nothing here.
        std::set<std::string> allowlist;
        if (!PermissionFilter::loadAllowlist(Settings::instance().getThirdPartyGrantablePath(), allowlist)) {
            LOG_ERROR(MSGID_ALLOWLIST_FAIL, 2,
                      PMLOGKS("APP_ID", id.c_str()),
                      PMLOGKS("PATH", Settings::instance().getThirdPartyGrantablePath().c_str()),
                      "Allowlist missing or malformed, granting no requested group");
        }

        std::vector<std::string> dropped;
        for (const auto &group : PermissionFilter::grantedGroups(requested, allowlist, &dropped))
            groups << group;
        for (const auto &group : dropped)
            LOG_WARNING(MSGID_PERMISSION_DROPPED, 2,
                        PMLOGKS("APP_ID", id.c_str()),
                        PMLOGKS("GROUP", group.c_str()),
                        "requiredPermissions group is not grantable to an installed app, dropped");
    } else {
        LOG_WARNING(MSGID_WRONG_SERVICEID, 1,
                    PMLOGKS("APP_ID", id.c_str()),
                    "#/requiredPermissions is missing in appinfo.json, set as public");
        groups << "public";
    }

    if (appInfo.isQml())
        groups << "application.operation";

    for (const auto &service : requiredServices)
        groups << Settings::instance().getGroupNameForService(service);

    // Finally, dump the permissions object into the file.
    JValue perm = Object() << JValue::KeyValue(id + allowedMask, groups);
    ofs << JUtil::toSimpleString(std::move(perm)) << std::endl;
    ofs.close();

    return true;
}

bool ServiceInstallerUtility::generatePermissionFileForWebApp(const std::string &path,
                                                              bool verified,
                                                              const AppInfo &appInfo,
                                                              const std::vector<std::string> &requiredServices)
{
    return generateUnifiedAppPermissionsFile(path,
                                             verified,
                                             Settings::instance().getLunaUnifiedAppJsonFileName(appInfo.getId()),
                                             appInfo,
                                             appInfo.getId(),
                                             "-*",
                                             requiredServices);
}

bool ServiceInstallerUtility::generatePermissionFileForNativeApp(const std::string &path,
                                                                 bool verified,
                                                                 const AppInfo &appInfo,
                                                                 const std::vector<std::string> &requiredServices)
{
    return generateUnifiedAppPermissionsFile(path,
                                             verified,
                                             Settings::instance().getLunaUnifiedAppJsonFileName(appInfo.getId()),
                                             appInfo,
                                             appInfo.getId(),
                                             "*",
                                             requiredServices);
}

bool ServiceInstallerUtility::generatePermissionFileForService(const std::string &path,
                                                               bool verified,
                                                               const ServiceInfo &servicesInfo,
                                                               const AppInfo &appInfo)
{
    return generateUnifiedAppPermissionsFile(path,
                                             verified,
                                             Settings::instance().getLunaUnifiedServiceJsonFileName(servicesInfo.getId()),
                                             appInfo,
                                             servicesInfo.getId(),
                                             "*");
}

bool ServiceInstallerUtility::generateAPIPermissionsFileForServiceNewSchema(const std::string &path,
                                                                   bool verified,
                                                                   const ServiceInfo &servicesInfo,
                                                                   const AppInfo &appInfo)
{
    if (!Utils::make_dir(path))
        return false;

    // Prepare API permissions file for service
    std::ofstream ofs { path + ("/" + Settings::instance().getLunaUnifiedAPIJsonFileName(servicesInfo.getId())) };
    if (!ofs)
        return false;

    using namespace pbnjson;

    pbnjson::JValue callback_method = Array();
    callback_method << (servicesInfo.getId() + "/info");
    callback_method << (servicesInfo.getId() + "/quit");
    pbnjson::JValue apiPerm = pbnjson::Object() << JValue::KeyValue("applicationinstall.interface", callback_method);
    // Dump the API permissions object into the file

    auto services = servicesInfo.getServiceList();
    LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForServiceNewSchema]  services : %s", services.stringify().c_str());

    for ( auto servicesItem : services.items())
    {
        LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForServiceNewSchema]  servicesItem : %s", servicesItem.stringify().c_str());

        auto commandList = servicesItem["Commands"];

        for ( auto commandListItem : commandList.items())
        {
            pbnjson::JValue apiArray = pbnjson::JArray ();
            std::string commandName = servicesInfo.getId() + "/" + commandListItem["name"].asString();
            auto groupList = servicesItem["groups"];
            for (auto groupListItem : groupList.items())
            {
            std::string commandGroup = servicesInfo.getId() + "." + groupListItem.asString();
            LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForServiceNewSchema]  commandGroup : %s", commandGroup.c_str());
            if(apiPerm.hasKey(commandGroup))
            {
                apiArray = apiPerm[commandGroup];
                apiArray << commandName;
            }
            else
                apiArray << commandName;

            apiPerm.put(commandGroup,apiArray);
            }
        }
    }
    LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForServiceNewSchema]  apiPerm json object: %s", apiPerm.stringify().c_str());

    ofs << JUtil::toSimpleString(std::move(apiPerm)) << std::endl;
    ofs.close();

    return true;

}

bool ServiceInstallerUtility::generateAPIPermissionsFileForService(const PathInfo &pathInfo,
                                                      const ServiceInfo &servicesInfo,
                                                      const AppInfo &appInfo)
{
    if ( servicesInfo.hasSchemaVersion() )
    {
        LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForService]  New Schema");
        return generateAPIPermissionsFileForServiceNewSchema(pathInfo.api_permissiond, pathInfo.verified, servicesInfo, appInfo);
    }
    else
    {
        LOG_DEBUG("[ServiceInstallerUtility::generateAPIPermissionsFileForService]  Old Schema");
        return generateAPIPermissionsFileForServiceOldSchema(pathInfo.api_permissiond, pathInfo.verified, servicesInfo, appInfo);
    }
}


bool ServiceInstallerUtility::generateGroupFileForServiceOldSchema(const std::string &path,
                                                                   bool verified,
                                                                   const ServiceInfo &servicesInfo,
                                                                   const AppInfo &appInfo)
{

    if (!Utils::make_dir(path))
        return false;

    // Prepare GroupFileForFile file for service
    std::ofstream ofs { path + ("/" + Settings::instance().getLunaUnifiedGroupJsonFileName(servicesInfo.getId())) };
    if (!ofs)
        return false;

    using namespace pbnjson;

    // Array of provided allowedNames  for target service
    JValue allowedNames = Array();
    allowedNames << (servicesInfo.getId());
    JValue group = Object() << JValue::KeyValue("allowedNames", allowedNames);
    std::string groupTrustLevel = PermissionFilter::kInstalledAppTrustLevel;
    pbnjson::JValue groupTrustLevelArray = pbnjson::JArray ();
    groupTrustLevelArray << groupTrustLevel;
    auto services = servicesInfo.getServiceList();
    LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceOldSchema]  services : %s", services.stringify().c_str());
    group.put(Settings::instance().getGroupNameForService(servicesInfo.getId()),groupTrustLevelArray);
    LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceOldSchema]  group json object: %s", group.stringify().c_str());
    ofs << JUtil::toSimpleString(std::move(group)) << std::endl;
    ofs.close();
    return true;

}

bool ServiceInstallerUtility::generateGroupFileForServiceNewSchema(const std::string &path,
                                                                   bool verified,
                                                                   const ServiceInfo &servicesInfo,
                                                                   const AppInfo &appInfo)
{

    if (!Utils::make_dir(path))
        return false;

    // Prepare GroupFileForFile file for service
    std::ofstream ofs { path + ("/" + Settings::instance().getLunaUnifiedGroupJsonFileName(servicesInfo.getId())) };
    if (!ofs)
        return false;

    using namespace pbnjson;

    // Array of provided allowedNames  for target service
    JValue allowedNames = Array();
    allowedNames << (servicesInfo.getId());
    JValue group = Object() << JValue::KeyValue("allowedNames", allowedNames);

    auto services = servicesInfo.getServiceList();
    LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceNewSchema]  services : %s", services.stringify().c_str());

    for ( auto servicesItem : services.items())
    {
        LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceNewSchema]  servicesItem : %s", servicesItem.stringify().c_str());

        auto groupList = servicesItem["groups"];

        for ( auto groupListItem : groupList.items())
        {
            pbnjson::JValue groupTrustLevelArray = pbnjson::JArray ();
            std::string groupName =  servicesInfo.getId() + "." + groupListItem ["name"].asString();
            // The package's own "acgTrustLevel" is not used: its callers
            // include the package's own app, whose role is never above
            // kInstalledAppTrustLevel, so "oem" would only lock it out.
            groupTrustLevelArray << PermissionFilter::kInstalledAppTrustLevel;
            LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceNewSchema]  groupListItem : %s", groupListItem.stringify().c_str());
            LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceNewSchema]  groupName : %s", groupName.c_str());
            group.put(groupName, groupTrustLevelArray);
        }
    }
    LOG_DEBUG("[ServiceInstallerUtility::generateGroupFileForServiceNewSchema]  group json object: %s", group.stringify().c_str());

    ofs << JUtil::toSimpleString(std::move(group)) << std::endl;
    ofs.close();

    return true;
}

bool ServiceInstallerUtility::generateGroupFileForService(const PathInfo &pathInfo,
                                                      const ServiceInfo &servicesInfo,
                                                      const AppInfo &appInfo)
{
    if ( servicesInfo.hasSchemaVersion() )
        return generateGroupFileForServiceNewSchema(pathInfo.groupd, pathInfo.verified, servicesInfo, appInfo);
    else
        return generateGroupFileForServiceOldSchema(pathInfo.groupd, pathInfo.verified, servicesInfo, appInfo);
}





bool ServiceInstallerUtility::generateAPIPermissionsFileForServiceOldSchema(const std::string &path,
                                                                   bool verified,
                                                                   const ServiceInfo &servicesInfo,
                                                                   const AppInfo &appInfo)
{

    if (!Utils::make_dir(path))
        return false;

    // Prepare API permissions file for service
    std::ofstream ofs { path + ("/" + Settings::instance().getLunaUnifiedAPIJsonFileName(servicesInfo.getId())) };
    if (!ofs)
        return false;

    using namespace pbnjson;

    // Array of provided methods masks - include all methods for target service
    JValue methods = Array();
    methods << (servicesInfo.getId() + "/*"); // Dump the API permissions object into the file
    JValue perms = Object() << JValue::KeyValue(Settings::instance().getGroupNameForService(servicesInfo.getId()), methods);

   //Create info and quit API's for all the node js services under the group applicationinstall.interface
   //These API's are addded by default by nodejs-module-webos-service
   //"applicationinstall.interface" group will be added in appinstalld's perm file

    JValue callback_methods = Array();
    callback_methods << (servicesInfo.getId() + "/info");
    callback_methods << (servicesInfo.getId() + "/quit");

    // Dump the API permissions object into the file
    perms.put("applicationinstall.interface", callback_methods);

    if (!verified)
        perms.put("arescli.interface", methods);

    ofs << JUtil::toSimpleString(std::move(perms)) << std::endl;

    ofs.close();

    return true;

}

bool ServiceInstallerUtility::generateServiceFile(std::string path,
                                                  const ServiceInfo &servicesInfo,
                                                  const AppInfo &appInfo)
{
    if (!Utils::make_dir(path))
        return false;

    std::string filename = path + "/" + servicesInfo.getId() + ".service";

    std::ofstream outputFile(filename.c_str());
    if (!outputFile.is_open())
        return false;

    LOG_DEBUG("Generated service file: service - %s ", servicesInfo.getId().c_str());

    std::string exec;
    if (servicesInfo.getType() == "native") {
        if (Settings::instance().isJailMode()) {
            // TODO As we support linux user, We need to discuss whether to continue using jailer.
            exec = servicesInfo.getExec(true);
        } else {
            exec = servicesInfo.getExec(true);
        }
    } else {
        exec = Settings::instance().getJsservicePath() + " -n " + servicesInfo.getPath(false);
    }

    outputFile << "[D-BUS Service]" << std::endl;
    outputFile << "Name=" << servicesInfo.getId() << std::endl;
    outputFile << "Exec=" << exec << std::endl;
    outputFile << "Type=dynamic" << std::endl;
    outputFile.close();

    return true;
}

bool ServiceInstallerUtility::generateManifestFile(const PathInfo &pathInfo,
                                                   const std::string& installBasePath,
                                                   const std::string& packageId,
                                                   PackageInfo &packageInfo,
                                                   const AppInfo &appInfo)
{
    pbnjson::JValue manifestObj = pbnjson::Object();
    pbnjson::JValue rolePrvFileArray = pbnjson::Array();
    pbnjson::JValue rolePubFileArray = pbnjson::Array();
    pbnjson::JValue roledFileArray = pbnjson::Array();
    pbnjson::JValue serviceFileArray = pbnjson::Array();
    pbnjson::JValue permissiondFileArray = pbnjson::Array();
    pbnjson::JValue api_permissiondFileArray = pbnjson::Array();
    pbnjson::JValue groupFileArray = pbnjson::Array();
    std::string fileDir = "";
    std::string filePath = "";

    std::vector<std::string> serviceLists;
    if (packageInfo.isLoaded())
        packageInfo.getServices(serviceLists);

    for (auto iter = serviceLists.begin(); iter != serviceLists.end(); ++iter) {
        std::string servicePath = installBasePath + Settings::instance().getServiceinstallPath() + "/" + (*iter);
        ServiceInfo serviceInfo(servicePath);
        LOG_DEBUG("[ServiceInstallerUtility] generateManifestFile : SchemaValidation started");
        if (!serviceInfo.isValidSchema()) {
            return false;
        }

        //generateRoleFileForService
        filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.roled);
        fileDir = filePath + "/" + Settings::instance().getLunaUnifiedServiceJsonFileName(serviceInfo.getId());
        roledFileArray.append(fileDir);

        //generatePermissionFileForService
        filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.permissiond);
        fileDir = filePath + "/" + Settings::instance().getLunaUnifiedServiceJsonFileName(serviceInfo.getId());
        permissiondFileArray.append(fileDir);

        //generateAPIPermissionsFileForService
        filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.api_permissiond);
        fileDir = filePath + "/" + Settings::instance().getLunaUnifiedAPIJsonFileName(serviceInfo.getId());
        api_permissiondFileArray.append(fileDir);

        //service files for service
        filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.serviced);
        fileDir = filePath + "/" + serviceInfo.getId() + ".service";
        serviceFileArray.append(fileDir);

        //group files for service
        filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.groupd);
        fileDir = filePath + "/" + Settings::instance().getLunaUnifiedGroupJsonFileName(serviceInfo.getId());
        groupFileArray.append(fileDir);

    }

    //generateRoleFileForApp
    filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.roled);
    fileDir = filePath + "/" + Settings::instance().getLunaUnifiedAppJsonFileName(appInfo.getId());
    roledFileArray.append(fileDir);

    //generatePermissionFileForApp
    filePath = adjustLunaDirForManifest(pathInfo.root, pathInfo.permissiond);
    fileDir = filePath + "/" + Settings::instance().getLunaUnifiedAppJsonFileName(appInfo.getId());
    permissiondFileArray.append(fileDir);

    //TODO : There is no case only service in package.
    //set id from the package (install() and remove() name the file by it) or
    //packageinfo.json, version from appinfo.json or packageinfo.json
    std::string id = LegacyAppHelpers::manifestId(packageId, packageInfo.getId(), !serviceLists.empty());
    // both ids come from files inside the package; the manifest file below is
    // named after this value, so it must not contain path components
    if (!Utils::isValidAppId(id)) {
        LOG_WARNING(MSGID_WRONG_SERVICEID, 1,
                    PMLOGKS(APP_ID, id.c_str()),
                    "Invalid id in package metadata");
        return false;
    }
    manifestObj.put("id", id);
    // ls-hubd refuses a manifest whose version is not MAJOR.MINOR.PATCH
    manifestObj.put("version", LegacyAppHelpers::toSemanticVersion(
        serviceLists.empty() ? appInfo.getVersion() : packageInfo.getVersion()));
    //Don't put empty configuration value
    if (0 < roledFileArray.arraySize())
        manifestObj.put("roleFiles", roledFileArray);
    if (0 < rolePubFileArray.arraySize())
        manifestObj.put("roleFilesPub", rolePubFileArray);
    if (0 < rolePrvFileArray.arraySize())
        manifestObj.put("roleFilesPrv", rolePrvFileArray);
    if (0 < serviceFileArray.arraySize())
        manifestObj.put("serviceFiles", serviceFileArray);
    if (0 < api_permissiondFileArray.arraySize())
        manifestObj.put("apiPermissionFiles", api_permissiondFileArray);
    if (0 < permissiondFileArray.arraySize())
        manifestObj.put("clientPermissionFiles", permissiondFileArray);
    if (0 < groupFileArray.arraySize())
        manifestObj.put("groupsFiles", groupFileArray);

    if (!Utils::make_dir(pathInfo.manifestsd))
        return false;

    std::string manifestfullPath = pathInfo.manifestsd + "/" + id + ".json";
    LOG_DEBUG("[ServiceInstallerUtility] generateManifestFile : manifestfullPath - %s", manifestfullPath.c_str());

    std::ofstream outputFile(manifestfullPath); //file name should be the same as "id" in manifest file
    if (!outputFile.is_open())
        return false;

    outputFile << JUtil::toSimpleString(std::move(manifestObj)) << std::endl;
    outputFile.close();

    return true;
}

std::string ServiceInstallerUtility::adjustLunaDirForManifest(const std::string &rootPath,
                                                              const std::string &relativePath)
{
    if (rootPath.empty()) {
        return relativePath;
    } else {
        std::size_t pos = relativePath.find(rootPath);
        if (pos == std::string::npos) {
            return relativePath;
        }
        std::string resultPath = relativePath;
        resultPath.erase(0, rootPath.length() + 1);
        return resultPath;
    }
}

