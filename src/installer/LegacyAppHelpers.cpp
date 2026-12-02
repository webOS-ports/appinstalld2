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

#include <unistd.h>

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

} // namespace LegacyAppHelpers
