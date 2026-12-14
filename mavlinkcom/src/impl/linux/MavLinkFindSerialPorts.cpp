// Copyright (C) Microsoft Corporation. 
// Copyright (C) 2025 IAMAI CONSULTING CORP

// MIT License. All rights reserved.

// Unreal's packaged libc headers hide POSIX declarations unless a feature
// profile is selected explicitly during the Windows-hosted cross-build.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include <codecvt>
#include <cstdio>
#include <stdio.h>
#include <iostream>
#include <locale>
#include <memory>
#include <sstream>

#include "MavLinkConnection.hpp"
#include "Utils.hpp"

// The Windows-hosted Unreal libc SDK does not declare these POSIX functions
// in its stdio headers, although the target Linux libc provides them.
extern "C" FILE* popen(const char* command, const char* mode);
extern "C" int pclose(FILE* stream);

using namespace mavlinkcom;
using namespace mavlinkcom_impl;

std::vector<SerialPortInfo> MavLinkConnection::findSerialPorts(int vid,
                                                               int pid) {
  unused(vid);  // avoid warning: unused parameter
  unused(pid);  // avoid warning: unused parameter
  // todo: alternative:  probably need to do an lstat on '/dev/serial/by-id' and
  // find something that looks like PX4 and return that name, or follow the
  // symbolic link to /dev/ttyACM0...

  std::string bash_command =
      "bash -c '"
      "for sysdevpath in $(find /sys/bus/usb/devices/usb*/ -name dev); do "
      "syspath=\"${sysdevpath%/dev}\"; devname=\"$(udevadm info -q name -p "
      "$syspath)\"; "
      "[[ \"$devname\" == \"bus/\"* ]] && continue; "
      "eval \"$(udevadm info -q property --export -p $syspath)\"; "
      "[[ -z \"$ID_SERIAL\" ]] && continue; "
      "echo \"/dev/$devname \"$ID_SERIAL\"\"; "
      "done"
      "'";

  std::vector<SerialPortInfo> ports;
  std::string command_result;
  {
    std::array<char, 128> buffer;
    std::shared_ptr<FILE> pipe(popen(bash_command.c_str(), "r"), pclose);
    if (!pipe) throw std::runtime_error("popen() failed!");
    while (!feof(pipe.get())) {
      if (fgets(buffer.data(), 128, pipe.get()) != nullptr)
        command_result += buffer.data();
    }
  }

  {
    std::stringstream ss(command_result);
    std::string port_name, display_name;
    std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>> converter;

    while (std::getline(ss, port_name, ' ') && std::getline(ss, display_name)) {
      SerialPortInfo portInfo;
      portInfo.pid = 0;
      portInfo.vid = 0;
      portInfo.displayName = converter.from_bytes(display_name);
      portInfo.portName = converter.from_bytes(port_name);

      ports.push_back(portInfo);
    }
  }

  return ports;
}
