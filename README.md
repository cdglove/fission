# Fission

[![Build and test all](https://github.com/cdglove/fission/actions/workflows/build.yml/badge.svg?branch=master)](https://github.com/cdglove/fission/actions/workflows/build.yml?query=branch%3Amaster)

Fission finds files and folders by name as you type, across every drive it
indexes. It's a cross-platform take on [Everything](https://www.voidtools.com/)
for Windows, macOS and Linux.

The name is a bad play on "File Searching".

## Background

I starting using Everything somewhere around 2005 and came to rely on it so
completely that I no longer used traditional File->Open dialogues: I would just
open Everything, find my file, and drag it into my program.

In 2020 my employer at the time banned Everything because of security concerns.
I appealed but lost, so I wrote a quick and dirty clone. It worked well enough
that I didn't need to make improvements for my basic usage, but it wasn't even
close to releasable quality. I slowly added some features such as file system
monitoring and cross platform support which is where it is now.

## Status

Fission is in early development.

- **macOS** is the most complete. The index stays up to date by reading the
  system's file change history (FSEvents), including changes made while Fission
  wasn't running.
- **Windows** scans NTFS drives directly from the Master File Table and tracks
  changes through the USN change journal, so the index stays current. Other
  file systems are scanned by walking directories. See
  [projects/ntfs](projects/ntfs/README.md).
- **Linux** builds and scans drives, but doesn't track changes yet, so the index
  is only as current as the last scan.

Searches can be plain text or regular expressions.

## Downloads

Releases are on the [releases page](https://github.com/cdglove/fission/releases/latest),
with one archive per platform: `fission-linux.tar.gz`, `fission-macos.tar.gz`
and `fission-windows.zip`. Each has the application, the daemon and the scripts
that install the daemon as a service; see [Running](#running). The programs
aren't signed.

Every push to `master` is also built and tested on all three platforms by
[GitHub Actions](https://github.com/cdglove/fission/actions/workflows/build.yml).
Those are debug builds, kept for 7 days, and downloading them needs a GitHub
login.

## How it works

Fission is two programs:

- **fission** is the application. It asks the daemon to scan the
  drives you choose, loads the database into memory, and keeps it up to date by
  asking the daemon for changes every second. Searching happens in memory, so
  results appear as you type. There's a native interface for each platform
  (Cocoa on macOS, Win32 on Windows and GTK 4 on Linux), plus a portable
  wxWidgets one, **fission-wx**.
- **fission-daemon** runs in the background as a system service, with the rights
  to read every drive. It scans drives into a database file on request, and
  reports what has changed on them since a given point.

The two talk over a local socket, using the protocol in
[`fission_daemon/Protocol.hpp`](projects/fission-daemon/include/fission_daemon/Protocol.hpp).

The database is [fsdb](projects/fsdb), a library that keeps every file and
directory in compact tables, with optional sorted orders ("fast sorts") so that
results can be shown sorted by name, size or date without sorting them each
time.

## Projects

| Project                                    | What it is                                                                                                      |
| ------------------------------------------ | --------------------------------------------------------------------------------------------------------------- |
| [fsdb](projects/fsdb)                      | The file system database: records, scanning, searching, sorting and views                                       |
| [fission-daemon](projects/fission-daemon)  | The background service that scans drives and reports changes                                                    |
| [fission-ui-common](projects/fission-ui-common) | The application's logic, independent of the UI toolkit                                                     |
| [fission-macos](projects/fission-macos)    | The native macOS application                                                                                    |
| [fission-win32](projects/fission-win32)    | The native Windows application                                                                                  |
| [fission-gtk](projects/fission-gtk)        | The native Linux application, built with GTK 4                                                                  |
| [fission-wx](projects/fission-wx)          | The cross-platform application, built with wxWidgets                                                            |
| [fission-cli](projects/fission-cli)        | A command-line tool that scans a path and searches it, for testing fsdb                                         |
| [fission-common](projects/fission-common)  | Logging and assertion handling shared by the programs                                                           |
| [ntfs](projects/ntfs/README.md)            | Reads NTFS volumes directly on Windows: the MFT and the USN change journal                                      |
| [utilities](projects/utilities)            | Small development tools                                                                                         |
| [daily](https://github.com/cdglove/daily)  | General-purpose utilities: containers, memory accounting, lock ordering, futures. Its own repository, fetched by CMake |

## Building

You need CMake 3.28 or later, Ninja, and a C++20 compiler: Apple Clang on macOS,
GCC or Clang on Linux, or Visual Studio 2022 on Windows. CMake downloads the
other dependencies (Boost, wxWidgets, Abseil, Google Benchmark and
[daily](https://github.com/cdglove/daily)) when it configures the build.

On Linux, wxWidgets needs GTK 3 and the native interface needs GTK 4:

```sh
sudo apt-get install libgtk-3-dev libgtk-4-dev
```

On Windows, build from a Visual Studio developer prompt, with
[NASM](https://www.nasm.us/) installed.

Then:

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

Debug builds use AddressSanitizer. Add `-DFISSION_DISABLE_SANITIZERS=ON` to
build without it, which Windows needs.

Add `-DFISSION_BUILD_WX=OFF` to skip the wxWidgets application, which also
avoids downloading and building wxWidgets.

## Running

Install the programs into `_install/` in the source directory:

```sh
cmake --install build
```

Then register and start the daemon as a system service. This asks for
administrator rights:

- macOS and Linux: `_install/service/create_service.sh`
- Windows: `_install\service\create_service.bat`

The same directory has scripts to stop, restart and remove the service.

Then run `fission` (or `fission-wx`) from `_install/`. The first time, it scans your internal
drives, which can take a few minutes. Choose drives, and what to index about
each file, under View > Options. The database is saved as `fission.db` in the
directory Fission runs from.

## Licence

Fission is licensed under the [Apache License, Version 2.0](LICENSE).
