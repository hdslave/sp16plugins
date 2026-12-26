// SPDX-License-Identifier: MIT
//
// The binary checks of SPEC 1.2 and 1.3, read from the file's ELF headers (no tools needed, any host platform), and
// the release ZIP check of SPEC 2.5, read from the ZIP's central directory.
#pragma once

#include <string>
#include <vector>

namespace sp16plugins::check
{

struct Finding
{
    std::string status;  // PASS, FAIL, WARN, INFO
    std::string section; // SPEC section
    std::string message;
};

struct ElfReport
{
    std::vector<Finding> findings;
    std::vector<std::string> exports; // defined dynamic symbols other than clap_entry
    bool elf = false;                 // the file is a 32-bit little-endian ARM ELF shared object
    bool entry = false;               // it exports clap_entry, a data object of a clap_plugin_entry_t's size
};

// path: the .clap file. The 1.2 result for an extra `sp16plugins_conformance_report` export is left to the caller, which
// knows whether the file is the conformance plug-in.
ElfReport checkUnitBinary(const std::string& path);

// SPEC 2.5: one .clap and LICENSES.txt at the top, and one optional folder for data. Two older forms get a WARN: documents
// in <Folder>/docs/, or one .clap under Plugins/, one optional support folder there and one optional
// PluginDocs/<Name>-docs/.
// Regular files with clean relative paths and no names that differ only in ASCII case.
std::vector<Finding> checkReleaseZip(const std::string& path);

} // namespace sp16plugins::check
