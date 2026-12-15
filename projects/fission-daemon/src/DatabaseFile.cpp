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
#include "fission_daemon/DatabaseFile.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>

#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/iostreams/device/file.hpp>
#include <boost/iostreams/device/mapped_file.hpp>
#include <boost/iostreams/stream.hpp>
#include <boost/serialization/string.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/throw_exception.hpp>

#include "fsdb/Database.hpp"

namespace fission_daemon {

namespace {
// Distinguishes database files from anything else, including databases
// written before the header existed. The types in the file carry their own
// versions, see BOOST_CLASS_VERSION.
constexpr std::uint32_t kMagic = 0x42445346; // "FSDB"
} // namespace

DatabaseFileHeader read_database_file(std::string const& path, fsdb::Database& db) {
  if(!boost::filesystem::exists(path)) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Database file does not exist: " + path));
  }

  using boost::iostreams::mapped_file_source;
  using boost::iostreams::stream;
  mapped_file_source file(path);
  if(!file.is_open()) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to open database file: " + path));
  }

  stream<mapped_file_source> ins(file, BOOST_IOS::in | BOOST_IOS::binary);
  boost::archive::binary_iarchive ar(ins);

  std::uint32_t magic = 0;
  ar >> magic;
  if(magic != kMagic) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Not a database file: " + path));
  }

  DatabaseFileHeader header;
  ar >> header >> db;
  if(!ins.good()) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to read database file: " + path));
  }
  return header;
}

void write_database_file(
    std::string const& path,
    DatabaseFileHeader const& header,
    fsdb::Database const& db) {
  // Unique so concurrent writers don't share a temporary file. The last one
  // to finish wins, and every candidate is a consistent header and database.
  boost::filesystem::path const temp_path = boost::filesystem::unique_path(
      path + ".%%%%-%%%%.tmp");
  try {
    using boost::iostreams::file_sink;
    using boost::iostreams::stream;
    file_sink file(
        temp_path.string(),
        BOOST_IOS::out | BOOST_IOS::binary | BOOST_IOS::trunc);
    if(!file.is_open()) {
      BOOST_THROW_EXCEPTION(
          std::runtime_error(
              "Failed to open database file for writing: " + temp_path.string()));
    }

    {
      // The default buffer of 4 KiB makes writing a large database take
      // several times longer. Larger than 256 KiB makes no difference.
      stream<file_sink> outs(file, 1 << 20);
      boost::archive::binary_oarchive ar(outs);
      ar << kMagic << header << db;
      outs.flush();
      if(!outs.good()) {
        BOOST_THROW_EXCEPTION(
            std::runtime_error(
                "Failed to write database file: " + temp_path.string()));
      }
    }
    file.close();

    boost::filesystem::rename(temp_path, path);
  }
  catch(...) {
    boost::system::error_code ec;
    boost::filesystem::remove(temp_path, ec);
    throw;
  }
}

} // namespace fission_daemon
