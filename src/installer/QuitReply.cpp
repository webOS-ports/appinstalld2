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
#include "QuitReply.h"

#include <cstring>

#include <luna-service2/lunaservice-errors.h>

namespace QuitReply {

bool meansClosed(const char *category, const char *method,
                 const pbnjson::JValue &payload, std::string &errorText)
{
    if (payload.isObject() && payload["returnValue"].isBoolean() && payload["returnValue"].asBool())
        return true;

    const bool busError = category && method && 0 == std::strcmp(category, LUNABUS_ERROR_CATEGORY);

    // the hub knows no such service, or knows it but it is not up
    if (busError && (0 == std::strcmp(method, LUNABUS_ERROR_SERVICE_NOT_EXIST) ||
                     0 == std::strcmp(method, LUNABUS_ERROR_SERVICE_DOWN)))
        return true;

    if (payload.isObject() && payload["errorText"].isString())
        errorText = payload["errorText"].asString();

    // the service is up but has no /quit. libluna-service2 sends a refused
    // call ("Denied method call ...") with the same error method, so only the
    // unknown-method text counts (transport.c, _LSTransportHandleUserMessageHandler)
    static const char kUnknownMethod[] = "Unknown method ";
    if (busError && 0 == std::strcmp(method, LUNABUS_ERROR_UNKNOWN_METHOD) &&
        0 == errorText.compare(0, sizeof(kUnknownMethod) - 1, kUnknownMethod))
        return true;
    if (errorText.empty())
        errorText = "Failed to quit nodejs service";
    return false;
}

} // namespace QuitReply
