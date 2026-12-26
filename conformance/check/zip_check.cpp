// SPDX-License-Identifier: MIT
//
// SPEC 2.5, a plug-in's release ZIP, read from the ZIP's central directory (PKWARE APPNOTE 4.3.12, 4.3.16).
#include "elf_check.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

namespace sp16plugins::check
{
namespace
{
uint16_t u16(const std::vector<uint8_t>& d, std::size_t o)
{
    return static_cast<uint16_t>(d[o] | d[o + 1] << 8);
}
uint32_t u32(const std::vector<uint8_t>& d, std::size_t o)
{
    return static_cast<uint32_t>(d[o]) | static_cast<uint32_t>(d[o + 1]) << 8 | static_cast<uint32_t>(d[o + 2]) << 16 |
           static_cast<uint32_t>(d[o + 3]) << 24;
}

std::string lower(std::string s) // ASCII only: FAT32's case rule (SPEC 2.5)
{
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool fitsStick(const std::string& part)
{
    return part.back() != ' ' && part.back() != '.' && part.find_first_of(":*?\"<>|") == std::string::npos &&
           std::none_of(part.begin(), part.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
}

bool isStickFolder(const std::string& name) // the places of STICK.md 1
{
    const auto n = lower(name);
    const auto ends = [&](const std::string& with) {
        return n.size() > with.size() && n.compare(n.size() - with.size(), with.size(), with) == 0;
    };
    return n == "projects" || n == "samples" || n == "presets" || n == "apps" || n == "data" ||
           n == "kernel" || n == "updates" || n == "pioneer dj sampler" || n == "toraiz" || ends("-app") || ends("-old") || ends("-system") || ends("-data") ||
           ends("-gui");
}

bool endsWithClap(const std::string& name)
{
    return name.size() > 5 && lower(name.substr(name.size() - 5)) == ".clap";
}
} // namespace

std::vector<Finding> checkReleaseZip(const std::string& path)
{
    std::vector<Finding> out;
    std::set<std::string> said;
    const auto fail = [&](const std::string& message) {
        if (said.insert(message).second)
            out.push_back({"FAIL", "2.5", message});
    };
    std::ifstream f(path, std::ios::binary);
    if (! f)
    {
        fail("cannot read " + path);
        return out;
    }
    const std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    // The end of central directory record: 22 bytes and a comment of up to 65535.
    std::size_t eocd = SIZE_MAX;
    for (std::size_t o = d.size() >= 22 ? d.size() - 22 : SIZE_MAX; o != SIZE_MAX && d.size() - o <= 22 + 65535; --o)
    {
        if (u32(d, o) == 0x06054b50u && u16(d, o + 20) == d.size() - o - 22)
        {
            eocd = o;
            break;
        }
        if (o == 0)
            break;
    }
    if (eocd == SIZE_MAX)
    {
        fail("not a ZIP file (no end of central directory record)");
        return out;
    }
    const uint16_t disk = u16(d, eocd + 4), entries = u16(d, eocd + 10);
    const uint32_t size = u32(d, eocd + 12), offset = u32(d, eocd + 16);
    if (entries == 0xFFFF || size == 0xFFFFFFFFu || offset == 0xFFFFFFFFu)
    {
        fail("a ZIP64 archive, which this check does not read");
        return out;
    }
    const auto directoryEnd = static_cast<uint64_t>(offset) + size;
    if (disk != 0 || u16(d, eocd + 6) != 0 || u16(d, eocd + 8) != entries || directoryEnd > eocd)
    {
        fail("a split or damaged ZIP (its central directory is not where the end record says)");
        return out;
    }

    struct Member
    {
        std::string name;
        std::vector<std::string> parts;
        bool folder;
    };
    std::vector<Member> members;
    std::vector<std::string> claps;
    std::map<std::string, std::string> otherFolders; // folders of support files: lowercase -> as written
    std::string docsFolder;
    std::map<std::string, std::string> seenDirs;     // lowercase folder path (no trailing /) -> as written
    std::map<std::string, std::string> seenFiles;    // lowercase file path -> as written
    std::size_t files = 0;
    std::size_t o = offset;
    for (uint16_t i = 0; i < entries; ++i)
    {
        if (directoryEnd - o < 46 || u32(d, o) != 0x02014b50u)
        {
            fail("a damaged central directory");
            return out;
        }
        const uint16_t madeBy = u16(d, o + 4), nameLen = u16(d, o + 28), extraLen = u16(d, o + 30), commentLen = u16(d, o + 32);
        const uint32_t external = u32(d, o + 38);
        const std::size_t recordSize = 46u + nameLen + extraLen + commentLen;
        if (recordSize > directoryEnd - o)
        {
            fail("a damaged central directory");
            return out;
        }
        const std::string name(reinterpret_cast<const char*>(d.data() + o + 46), nameLen);
        o += recordSize;

        const bool folder = ! name.empty() && name.back() == '/';
        // Unix mode bits: for archives made on Unix or macOS (Info-ZIP, bsdtar, Archive Utility).
        const uint32_t host = madeBy >> 8, type = (host == 3 || host == 19) ? (external >> 16) & 0170000u : 0;
        if (type == 0120000u)
        {
            fail("\"" + name + "\" is a symbolic link (members are regular files)");
            continue;
        }
        if (type && type != (folder ? 040000u : 0100000u))
        {
            fail("\"" + name + "\" is not a regular file or a folder");
            continue;
        }
        if (name.find('\\') != std::string::npos)
        {
            fail("\"" + name + "\" has a backslash (paths use /)");
            continue;
        }
        if (name.find('\0') != std::string::npos)
        {
            fail("a ZIP path contains a NUL byte");
            continue;
        }
        if (name.empty() || name[0] == '/' || (name.size() > 1 && name[1] == ':'))
        {
            fail("\"" + name + "\" is not a relative path");
            continue;
        }
        std::vector<std::string> parts;
        bool clean = true;
        for (std::size_t start = 0, k = 0; k <= name.size(); ++k)
            if (k == name.size() || name[k] == '/')
            {
                const std::string part = name.substr(start, k - start);
                if (! (k == name.size() && folder))
                {
                    clean = clean && ! part.empty() && part != "." && part != "..";
                    parts.push_back(part);
                }
                start = k + 1;
            }
        if (! clean)
        {
            fail("\"" + name + "\" has an empty, . or .. folder name");
            continue;
        }
        if (const auto invalid = std::find_if_not(parts.begin(), parts.end(), fitsStick); invalid != parts.end())
        {
            fail("\"" + name + "\" has a path component that cannot be used on the stick: \"" + *invalid + "\"");
            continue;
        }
        // On FAT32, every folder prefix and file name is case-insensitive in ASCII (SPEC 2.5).
        bool clash = false;
        const std::size_t dirLevels = folder ? parts.size() : (parts.empty() ? 0 : parts.size() - 1);
        std::string prefix;
        for (std::size_t k = 0; k < dirLevels; ++k)
        {
            prefix = k ? prefix + "/" + parts[k] : parts[k];
            const std::string key = lower(prefix);
            if (const auto it = seenFiles.find(key); it != seenFiles.end())
            {
                fail("\"" + it->second + "\" and \"" + prefix + "/\" have the same name on FAT32");
                clash = true;
                break;
            }
            if (const auto it = seenDirs.find(key); it != seenDirs.end() && it->second != prefix)
            {
                fail("\"" + it->second + "/\" and \"" + prefix + "/\" differ only in ASCII case (one name on FAT32)");
                clash = true;
                break;
            }
            seenDirs.emplace(key, prefix);
        }
        if (clash)
            continue;
        if (! folder)
        {
            const std::string key = lower(name);
            if (const auto it = seenFiles.find(key); it != seenFiles.end())
            {
                fail(it->second == name ? "\"" + name + "\" is in the ZIP twice"
                                        : "\"" + it->second + "\" and \"" + name +
                                              "\" differ only in ASCII case (one name on FAT32)");
                continue;
            }
            if (const auto it = seenDirs.find(key); it != seenDirs.end())
            {
                fail("\"" + it->second + "/\" and \"" + name + "\" have the same name on FAT32");
                continue;
            }
            seenFiles.emplace(key, name);
        }

        members.push_back({name, std::move(parts), folder});
    }

    // The oldest form unzips at the root of the stick and has a Plugins/ folder. The launcher installs the current form
    // from updates/, or the player drags its .clap, and its data folder if any, into the stick's Plugins/ folder.
    bool licences = false, docs = false; // LICENSES.txt at the top; documents in <Folder>/docs/, as older releases had
    const bool older = std::any_of(members.begin(), members.end(), [](const Member& m) {
        const auto top = lower(m.parts.front());
        return top == "plugins" || top == "plugindocs";
    });
    for (const auto& [name, parts, folder] : members)
    {
        bool clean = true;
        if (! older)
        {
            for (std::size_t k = 0; k < parts.size() && clean; ++k)
                if (endsWithClap(parts[k]) && (folder || k + 1 < parts.size()))
                {
                    fail("\"" + name + "\" is inside a .clap folder (a macOS bundle; for the unit a .clap is one file)");
                    clean = false;
                }
            if (! clean)
                continue;
            if (! folder)
                ++files;
            if (! folder && endsWithClap(parts.back()))
            {
                if (parts.size() == 1)
                    claps.push_back(name);
                else
                    fail("\"" + name + "\" is in a folder (the .clap is at the top of the ZIP)");
            }
            else if (parts.size() == 1 && ! folder)
            {
                if (name == "LICENSES.txt")
                    licences = true;
                else if (name != "package.txt")
                    fail("\"" + name + "\" is beside the .clap (only LICENSES.txt and package.txt go there; data goes in "
                         "one <Folder>/, and the manual is a separate download)");
            }
            else if (isStickFolder(parts.front()))
                fail("\"" + parts.front() + "/\" is a folder of the stick, " +
                     (lower(parts.front()) == "samples"   ? "the user's audio files"
                      : lower(parts.front()) == "presets" ? "the user's presets"
                                                          : "not the plug-in's own"));
            else
            {
                otherFolders.emplace(lower(parts.front()), parts.front());
                docs = docs || (parts.size() > (folder ? 1u : 2u) && lower(parts[1]) == "docs");
            }
            continue;
        }
        const bool documentation = parts.front() == "PluginDocs";
        if (parts.front() != "Plugins" && ! documentation)
        {
            if (parts.size() == 1 && ! folder)
                fail("\"" + name + "\" is at the stick's root");
            else if (lower(parts.front()) == "presets")
                fail("\"" + name + "\" is in Presets/, the user's presets");
            else if (lower(parts.front()) == "samples")
                fail("\"" + name + "\" is in Samples/, the user's audio files");
            else
                fail("\"" + parts.front() + "/\" is a root folder other than Plugins/ or PluginDocs/");
            continue;
        }
        for (std::size_t k = 1; k + 1 < parts.size() || (folder && k < parts.size()); ++k)
            if (endsWithClap(parts[k]))
            {
                fail("\"" + name + "\" is inside a .clap folder (a macOS bundle; for the unit a .clap is one file)");
                clean = false;
                break;
            }
        if (! clean)
            continue;
        if (documentation)
        {
            if (parts.size() == 1 && folder)
                continue; // the shared root's directory entry
            const std::size_t depth = folder ? 2 : 3;
            if (parts.size() < depth || parts[1].size() <= 5 || parts[1].compare(parts[1].size() - 5, 5, "-docs") != 0)
                fail("\"" + name + "\" must be under PluginDocs/<Name>-docs/");
            else if (! folder && endsWithClap(parts.back()))
                fail("\"" + name + "\" is a .clap in PluginDocs/; install binaries under Plugins/");
            else if (! docsFolder.empty() && docsFolder != parts[1])
                fail("documentation belongs to a single folder under PluginDocs/");
            else
            {
                docsFolder = parts[1];
                files += ! folder;
            }
            continue;
        }
        if (folder)
            continue;
        ++files;
        if (endsWithClap(parts.back()))
        {
            if (parts.size() == 2 || parts.size() == 3)
                claps.push_back(name);
            else
                fail("\"" + name + "\" is deeper than Plugins/<Folder>/");
        }
        else if (parts.size() == 2)
            fail("\"" + name + "\" is directly in Plugins/ (other files go under one Plugins/<Folder>/)");
        else
            otherFolders.emplace(lower(parts[1]), parts[1]);
    }
    if (claps.empty())
        fail(older ? "no .clap file under Plugins/" : "no .clap file at the top of the ZIP");
    else if (claps.size() > 1)
        fail(std::to_string(claps.size()) + " .clap files (exactly one: \"" + claps[0] + "\", \"" + claps[1] + "\"" +
             (claps.size() > 2 ? ", ..." : "") + ")");
    if (otherFolders.size() > 1)
    {
        std::string list;
        for (const auto& [key, folder] : otherFolders)
            list += (list.empty() ? "" : ", ") + folder + "/";
        fail("other files in " + std::to_string(otherFolders.size()) + " folders" + (older ? " under Plugins/" : "") + " (" +
             list + "): one folder of its own");
    }
    if (! older && ! licences && ! docs)
        fail("no LICENSES.txt at the top of the ZIP (the plug-in's licence and the notices of what is in it)");
    if (! out.empty())
        return out;
    if (docs)
        out.push_back({"WARN", "2.5",
                       "an older form, with documents in " + otherFolders.begin()->second +
                           "/docs/, which end up in the stick's Plugins/ folder. Make the manual a separate download and "
                           "put the licences in LICENSES.txt at the top of the ZIP"});
    if (older)
        out.push_back({"WARN", "2.5",
                       "the older form, with a Plugins/ folder: a player who drags it onto the stick on a Mac and chooses "
                       "Replace loses every other plug-in. Put the .clap and LICENSES.txt at the top of the ZIP"});
    out.push_back({"PASS", "2.5",
                   "one .clap, \"" + claps[0] + "\", and " + std::to_string(files - 1) + " other file(s)" +
                       (otherFolders.empty() ? std::string()
                                             : std::string(", support in ") + (older ? "Plugins/" : "") +
                                                   otherFolders.begin()->second + "/") +
                       (docsFolder.empty() ? std::string() : ", docs in PluginDocs/" + docsFolder + "/") + " (" +
                       std::to_string(entries) + " entries)"});
    return out;
}

} // namespace sp16plugins::check
