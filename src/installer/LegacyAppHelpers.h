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

} // namespace LegacyAppHelpers

#endif // LEGACYAPPHELPERS_H
