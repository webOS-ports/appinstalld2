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
 * Before a package is replaced or removed, appinstalld asks each of its JS
 * services to /quit. A service the hub does not know - its package was
 * installed without an LS2 manifest - is not running, so that answer must not
 * fail the install; any other refusal still does.
 */

#include "testfw.h"

#include "installer/QuitReply.h"

#include <luna-service2/lunaservice-errors.h>

#include <pbnjson.hpp>

namespace {

pbnjson::JValue json(const char *text)
{
    return pbnjson::JDomParser::fromString(text);
}

} // namespace

TEST(quitReply_success_means_closed)
{
    std::string err;
    CHECK(QuitReply::meansClosed("/", "quit", json("{\"returnValue\":true}"), err));
    CHECK(err.empty());
}

// What libluna-service2 itself answers (callmap.c) when the hub has no such service.
TEST(quitReply_unknown_service_means_closed)
{
    std::string err;
    CHECK(QuitReply::meansClosed(LUNABUS_ERROR_CATEGORY, LUNABUS_ERROR_SERVICE_NOT_EXIST,
                                 json("{\"returnValue\":false,\"errorCode\":-1,"
                                      "\"errorText\":\"Service does not exist: com.example.app.service.\"}"),
                                 err));
}

// callmap.c: the hub knows the service but it is not up (a legacy app's
// service that did not start)
TEST(quitReply_service_down_means_closed)
{
    std::string err;
    CHECK(QuitReply::meansClosed(LUNABUS_ERROR_CATEGORY, LUNABUS_ERROR_SERVICE_DOWN,
                                 json("{\"serviceName\":\"com.example.app.service\",\"returnValue\":false,"
                                      "\"errorCode\":-1,\"errorText\":\"com.example.app.service is not running.\"}"),
                                 err));
}

// transport.c: a legacy mojoservice has no /quit; it ends itself once idle
TEST(quitReply_service_without_quit_means_closed)
{
    std::string err;
    CHECK(QuitReply::meansClosed(LUNABUS_ERROR_CATEGORY, LUNABUS_ERROR_UNKNOWN_METHOD,
                                 json("{\"returnValue\":false,\"errorCode\":-1,"
                                      "\"errorText\":\"Unknown method \\\"quit\\\" for category \\\"/\\\"\"}"),
                                 err));
}

// the same error method carries a refusal; that still fails the install
TEST(quitReply_denied_quit_fails_the_install)
{
    std::string err;
    CHECK(!QuitReply::meansClosed(LUNABUS_ERROR_CATEGORY, LUNABUS_ERROR_UNKNOWN_METHOD,
                                  json("{\"returnValue\":false,\"errorCode\":-1,"
                                       "\"errorText\":\"Denied method call \\\"quit\\\" for category \\\"/\\\"\"}"),
                                  err));
    CHECK(err == "Denied method call \"quit\" for category \"/\"");
}

// only the bus's own reply counts, not a service saying the same words
TEST(quitReply_only_the_bus_says_unknown_method)
{
    std::string err;
    CHECK(!QuitReply::meansClosed("/", "quit",
                                  json("{\"returnValue\":false,\"errorText\":\"Unknown method x\"}"), err));
    // nor the error method's name outside the bus's error category
    CHECK(!QuitReply::meansClosed("/", LUNABUS_ERROR_UNKNOWN_METHOD,
                                  json("{\"returnValue\":false,\"errorText\":\"Unknown method x\"}"), err));
}

TEST(quitReply_service_refusing_fails_the_install)
{
    std::string err;
    CHECK(!QuitReply::meansClosed("/", "quit",
                                  json("{\"returnValue\":false,\"errorText\":\"busy\"}"), err));
    CHECK(err == "busy");
}

// The same words from the service itself, rather than the bus, are not trusted.
TEST(quitReply_only_the_bus_says_a_service_does_not_exist)
{
    std::string err;
    CHECK(!QuitReply::meansClosed("/", "quit",
                                  json("{\"returnValue\":false,\"errorText\":\"Service does not exist: x.\"}"),
                                  err));
}

TEST(quitReply_other_bus_errors_fail_the_install)
{
    std::string err;
    CHECK(!QuitReply::meansClosed(LUNABUS_ERROR_CATEGORY, LUNABUS_ERROR_PERMISSION_DENIED,
                                  json("{\"returnValue\":false,\"errorCode\":-1,"
                                       "\"errorText\":\"Not permitted to send to x.\"}"),
                                  err));
    CHECK(err == "Not permitted to send to x.");
}

TEST(quitReply_garbage_fails_with_a_reason)
{
    std::string err;
    CHECK(!QuitReply::meansClosed(nullptr, nullptr, json("not json"), err));
    CHECK(err == "Failed to quit nodejs service");
    err.clear();
    CHECK(!QuitReply::meansClosed("/", "quit", json("{\"returnValue\":\"true\"}"), err));
}
