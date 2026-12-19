#pragma once

// Text commands shared by the serial console and the on-screen buttons. Run on the jobs task.
//   help                  list commands
//   scan                  scan for ExpressLRS access points
//   connect               join the strongest "ExpressLRS RX"
//   id                    identify the receiver (version, target, product, ...)
//   opts                  read /options.json (binding UID, domain, ...; Wi-Fi password masked)
//   hw                    read /hardware.json
//   read                  scan + connect + id + opts + hw
//   backup                download the running firmware to /sdcard/elrs/backups
//   inspect [path]        image layout, sha256 and ELRS trailer of a firmware file (default: last backup)
//   away [seconds]        leave the receiver's Wi-Fi, wait (default 20 s), rejoin and identify
//   disc                  leave the receiver's Wi-Fi
//   info                  board info (chip, memory, SD, battery)
//   sdtest                1 MB SD write/read/compare test

namespace commands {

void run(const char *line);
bool last_ok();  // result of the last command (drives the LED)

}  // namespace commands
