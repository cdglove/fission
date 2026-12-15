# ntfs

Reads NTFS volumes directly on Windows:

- `MftParser` and `MftReader` read the Master File Table, which lists every
  file and directory on the volume. Reading it is much faster than walking
  directories.
- `UsnParser` and `UsnReader` read the volume's USN change journal, which
  records every change to its files and directories.
- `Volume` opens a volume by its root, such as `C:\`.

Opening a volume this way needs administrator rights.

Used on Windows by `fsdb::RecordCollector` (via `fission-daemon`) to scan NTFS
drives from the MFT, and by `fission-daemon` to track their changes from the
USN journal.
