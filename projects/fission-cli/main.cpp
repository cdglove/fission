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
#include <algorithm>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/range/algorithm/transform.hpp>
#include <boost/range/iterator_range_core.hpp>
#include <boost/timer/timer.hpp>
#include <boost/utility/string_view.hpp>
#include <boost/utility/string_view_fwd.hpp>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "fsdb/Algorithm.hpp"
#include "fsdb/Config.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/RecordCollector.hpp"
#include "fsdb/RecordMatch.hpp"

struct Command {
  bool find_files = false;
  bool find_dirs = false;
  bool find_paths = false;
  bool help_requested = false;
  bool force_print = false;
  std::vector<fsdb::StringView> search_terms;
};

std::ostream& log_error() {
  std::cerr << "Error: ";
  return std::cerr;
}

Command parse_command(std::string_view input) {
  Command cmd;
  std::vector<boost::iterator_range<std::string_view::iterator>> parsed_options;
  boost::algorithm::split(parsed_options, input, boost::algorithm::is_space());
  std::vector<std::string_view> options;
  options.resize(parsed_options.size());
  boost::transform(parsed_options, options.begin(), [](auto view) {
    return std::string_view{
        std::addressof(*view.begin()),
        static_cast<std::size_t>(std::distance(view.begin(), view.end()))};
  });

  for(std::string_view opt : options) {
    if(opt.starts_with("-")) {
      for(auto flag = opt.cbegin() + 1; flag != opt.cend(); ++flag) {
        if(*flag == 'h') {
          cmd.help_requested = true;
          return cmd;
        }
        else if(*flag == 'f') {
          cmd.find_files = true;
        }
        else if(*flag == 'd') {
          cmd.find_dirs = true;
        }
        else if(*flag == 'p') {
          cmd.find_paths = true;
        }
        else if(*flag == 'l') {
          cmd.force_print = true;
        }
        else {
          log_error() << "Unknown option: " << *flag << std::endl;
          cmd.help_requested = true;
        }
      }
    }
    else {
      cmd.search_terms.push_back(opt);
    }
  }

  return cmd;
}

void print_help() {
  std::cout << "Usage:\n"
               "fission-cmd <paths to index> \n"
               "Example: fission-cmd C:\\\n\n";
  std::cout << "Commands: \n"
               "Commands may be entered at the > prompt.\n"
               "-h Displays help message\n"
               "-f <search terms>   Search for matching file names\n"
               "-d <search terms>   Search for matching directories\n"
               "-p <search terms>   Find files with matching paths\n"
               "-a <search terms>   Find everything (shortcut for -fdp)\n"
               "-l Don't prompt for long file list.\n"
               "\n"
               "Options may be combined.\n"
               "For example -fd to find files and directories."
            << std::endl;
}

void prompt() {
  std::cout << "> ";
}

struct AutoPrompter {
  ~AutoPrompter() {
    prompt();
  }
};

int main(int argc, char** argv) {
  if(argc < 2) {
    print_help();
    return 0;
  }

  char const* const timer_format = "%w seconds (%u user, %s sys)";
  fsdb::Database db;
  for(int i = 1; i < argc; ++i) {
    std::cout << "Indexing " << argv[i] << std::endl;
    boost::timer::cpu_timer collection_timer;
    fsdb::BulkRecordAdder adder = db.begin_bulk_add();
    fsdb::RecordCollector collector(adder);
    collector.collect_path(argv[i]);
    collection_timer.stop();
    std::cout << "Collected " << db.file_count() << " files in "
              << collection_timer.format(3, timer_format) << "." << std::endl;
    collector.commit();
  }

  std::string user_command;
  std::vector<fsdb::File> found;
  prompt();
  while(std::getline(std::cin, user_command)) {
    AutoPrompter prompter_;
    found.clear();
    Command cmd = parse_command(user_command);

    if(cmd.help_requested) {
      print_help();
      continue;
    }

    if(cmd.search_terms.empty()) {
      std::cout << "Missing search term." << std::endl;
      continue;
    }

    boost::timer::cpu_timer search_timer;
    find_files(
        db,
        fsdb::MatchAny<fsdb::MatchName>(cmd.search_terms),
        std::back_inserter(found));
    search_timer.stop();
    std::cout << "Found " << found.size() << " files in "
              << search_timer.format(3, timer_format) << "." << std::endl;

    std::vector<std::string> paths;
    paths.resize(found.size());
    boost::timer::cpu_timer path_timer;
    std::transform(found.begin(), found.end(), paths.begin(), [&db](fsdb::File file) {
      return file.path(db).native_string();
    });
    path_timer.stop();
    std::cout << "Converted paths in " << path_timer.format(3, timer_format)
              << "." << std::endl;

    if(paths.size() > 100 && !cmd.force_print) {
      std::cout << "More than 100 files found. Print them all (y/n)? ";
      char answer;
      std::cin >> answer;
      if(answer != 'y') {
        continue;
      }
    }

    std::copy(
        paths.begin(),
        paths.end(),
        std::ostream_iterator<boost::filesystem::path>(std::cout, "\n"));
  }
  return 0;
}