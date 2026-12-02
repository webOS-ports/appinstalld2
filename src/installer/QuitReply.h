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
#ifndef QUITREPLY_H
#define QUITREPLY_H

#include <string>

#include <pbnjson.hpp>

namespace QuitReply {

/**
 * Whether the reply to a JS service's /quit, sent before its package is
 * replaced or removed, means the service is no longer running.
 *
 * category and method are the reply's (LSMessageGetCategory/-Method), payload
 * its parsed JSON. A service the hub has never heard of - one installed without
 * an LS2 manifest, as com.palm.appinstaller did - is not running either: the
 * library answers that call with LUNABUS_ERROR_SERVICE_NOT_EXIST, and failing
 * the install on it left such a package impossible to upgrade. Nor is one the
 * hub knows but which is not up (LUNABUS_ERROR_SERVICE_DOWN: a legacy app's
 * service that failed to start). A service that is up but has no /quit
 * (LUNABUS_ERROR_UNKNOWN_METHOD, "Unknown method ...": a legacy mojoservice,
 * which ends itself once idle) cannot be asked to close, and does not hold
 * the install up either. A refused /quit ("Denied method call ...", sent with
 * the same error method) still fails.
 *
 * On false, errorText says why.
 */
bool meansClosed(const char *category, const char *method,
                 const pbnjson::JValue &payload, std::string &errorText);

} // namespace QuitReply

#endif // QUITREPLY_H
