// Copyright (c) 2026 Christopher Glover.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
// NOLINTNEXTLINE(bugprone-macro-parentheses): Boost.Test turns it into the name
#define BOOST_TEST_MODULE fission - ui - common
#include <boost/test/unit_test.hpp>

#include "absl/log/globals.h"
#include "absl/log/initialize.h"

namespace {
// Tests check what was logged with TestLogSink; keep it off stderr.
struct QuietLogging {
  QuietLogging() {
    // Before this, absl writes everything to stderr regardless of threshold.
    absl::InitializeLog();
    absl::SetStderrThreshold(absl::LogSeverityAtLeast::kInfinity);
  }
};
} // namespace

BOOST_TEST_GLOBAL_FIXTURE(QuietLogging);
