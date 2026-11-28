// SPDX-License-Identifier: MIT
//
// The binary checks of SPEC 1.2 and 1.3, read from the file's ELF headers (no tools needed, any host platform).
#pragma once

#include <string>
#include <vector>

namespace sixteen::check
{

struct ElfFinding
{
    std::string status;  // PASS, FAIL, WARN, INFO
    std::string section; // SPEC section
    std::string message;
};

struct ElfReport
{
    std::vector<ElfFinding> findings;
    std::vector<std::string> exports; // defined dynamic symbols other than clap_entry
    bool elf = false;                 // the file is a 32-bit little-endian ARM ELF shared object
};

// path: the .clap file. The 1.2 result for an extra `sixteen_conformance_report` export is left to the caller, which
// knows whether the file is the conformance plug-in.
ElfReport checkUnitBinary(const std::string& path);

} // namespace sixteen::check
