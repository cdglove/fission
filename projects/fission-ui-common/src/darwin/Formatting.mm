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
#include "fission/ui/Formatting.hpp"

#import <Foundation/Foundation.h>

namespace fission::ui {

namespace {

NSNumberFormatter* IntegerFormatter() {
  static NSNumberFormatter* formatter = [] {
    NSNumberFormatter* f = [[NSNumberFormatter alloc] init];
    f.locale = [NSLocale currentLocale];
    f.numberStyle = NSNumberFormatterDecimalStyle;
    f.usesGroupingSeparator = YES;
    f.maximumFractionDigits = 0;
    return f;
  }();
  return formatter;
}

NSNumberFormatter* FractionFormatter(int precision) {
  if (precision == 1) {
    static NSNumberFormatter* formatter1 = [] {
      NSNumberFormatter* f = [[NSNumberFormatter alloc] init];
      f.locale = [NSLocale currentLocale];
      f.numberStyle = NSNumberFormatterDecimalStyle;
      f.usesGroupingSeparator = YES;
      f.minimumFractionDigits = 1;
      f.maximumFractionDigits = 1;
      return f;
    }();
    return formatter1;
  }
  static NSNumberFormatter* formatter2 = [] {
    NSNumberFormatter* f = [[NSNumberFormatter alloc] init];
    f.locale = [NSLocale currentLocale];
    f.numberStyle = NSNumberFormatterDecimalStyle;
    f.usesGroupingSeparator = YES;
    f.minimumFractionDigits = 2;
    f.maximumFractionDigits = 2;
    return f;
  }();
  return formatter2;
}

} // namespace

std::string FormatCount(std::uint64_t n) {
  NSString* s = [IntegerFormatter() stringFromNumber:@(n)];
  return s ? std::string(s.UTF8String) : std::string();
}

// Declared in Formatting.cpp.
std::string FormatFractionPlatform( // NOLINT(misc-use-internal-linkage)
    double value,
    int precision) {
  NSString* s = [FractionFormatter(precision) stringFromNumber:@(value)];
  return s ? std::string(s.UTF8String) : std::string();
}

std::string FormatTime(std::time_t t) {
  static NSDateFormatter* formatter = [] {
    NSDateFormatter* f = [[NSDateFormatter alloc] init];
    f.locale = [NSLocale currentLocale];
    f.dateStyle = NSDateFormatterShortStyle;
    f.timeStyle = NSDateFormatterMediumStyle;
    return f;
  }();
  NSDate* date = [NSDate dateWithTimeIntervalSince1970:static_cast<double>(t)];
  NSString* s = [formatter stringFromDate:date];
  return s ? std::string(s.UTF8String) : std::string();
}

} // namespace fission::ui
