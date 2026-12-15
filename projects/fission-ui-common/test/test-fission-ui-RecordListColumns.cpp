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
#include <boost/test/unit_test.hpp>

#include <vector>

#include "TestPrinters.hpp"
#include "fission/ui/RecordListColumns.hpp"

using fission::ui::RecordListColumn;
using fission::ui::RecordListLayout;
using fsdb::RecordAttribute;

BOOST_AUTO_TEST_SUITE(record_list_columns)

BOOST_AUTO_TEST_CASE(default_shows_every_column_in_order) {
  RecordListLayout const layout;
  BOOST_TEST(
      (layout.visible() == std::vector<RecordAttribute>(
                               fission::ui::kRecordListAttributes.begin(),
                               fission::ui::kRecordListAttributes.end())));
  BOOST_TEST((layout.position(RecordAttribute::Size) == 2L));
}

BOOST_AUTO_TEST_CASE(given_columns_are_made_valid) {
  RecordListLayout const layout({
      {.attribute = RecordAttribute::Size, .visible = true, .width = 5},
      {.attribute = RecordAttribute::None, .visible = true, .width = 50},
      {.attribute = RecordAttribute::Name, .visible = false, .width = 300},
      {.attribute = RecordAttribute::Size, .visible = false, .width = 90},
  });
  auto const& columns = layout.columns();
  BOOST_REQUIRE(columns.size() == fission::ui::kRecordListAttributes.size());
  // The given order first, then the missing ones, hidden.
  BOOST_TEST((columns[0].attribute == RecordAttribute::Size));
  BOOST_TEST(columns[0].width == RecordListLayout::kMinWidth);
  BOOST_TEST((columns[1].attribute == RecordAttribute::Name));
  BOOST_TEST(!columns[1].visible);
  BOOST_TEST(columns[1].width == 300);
  BOOST_TEST((columns[2].attribute == RecordAttribute::Path));
  BOOST_TEST(!columns[2].visible);
  BOOST_TEST((layout.visible() == std::vector{RecordAttribute::Size}));
}

BOOST_AUTO_TEST_CASE(a_layout_with_nothing_visible_shows_the_first) {
  RecordListLayout const layout({
      {.attribute = RecordAttribute::Path, .visible = false, .width = 100},
  });
  BOOST_TEST((layout.visible() == std::vector{RecordAttribute::Path}));
}

BOOST_AUTO_TEST_CASE(hiding_keeps_the_column_in_place) {
  RecordListLayout layout;
  BOOST_TEST(layout.set_visible(RecordAttribute::Path, false));
  BOOST_TEST(!layout.is_visible(RecordAttribute::Path));
  BOOST_TEST(!layout.position(RecordAttribute::Path).has_value());
  BOOST_TEST((layout.position(RecordAttribute::Size) == 1L));

  BOOST_TEST(layout.set_visible(RecordAttribute::Path, true));
  BOOST_TEST((layout.position(RecordAttribute::Path) == 1L));
  BOOST_TEST((layout == RecordListLayout()));
}

BOOST_AUTO_TEST_CASE(the_last_visible_column_cannot_be_hidden) {
  RecordListLayout layout({{.attribute = RecordAttribute::Name}});
  BOOST_TEST(!layout.set_visible(RecordAttribute::Name, false));
  BOOST_TEST(layout.is_visible(RecordAttribute::Name));
}

BOOST_AUTO_TEST_CASE(widths_have_a_minimum) {
  RecordListLayout layout;
  layout.set_width(RecordAttribute::Name, 3);
  layout.set_width(RecordAttribute::Path, 250);
  BOOST_TEST(layout.columns()[0].width == RecordListLayout::kMinWidth);
  BOOST_TEST(layout.columns()[1].width == 250);
}

BOOST_AUTO_TEST_SUITE_END()
