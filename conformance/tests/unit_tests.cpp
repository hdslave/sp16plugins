// SPDX-License-Identifier: MIT
//
// Unit tests of the kit's own pieces: the params-v1 writer and reader (SPEC 7.2), the ELF reader's refusals and the
// release ZIP check (SPEC 2.5).
#include "../check/elf_check.h"
#include "kit_host.h"

#include <clocale>
#include <initializer_list>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace sp16plugins;

namespace
{
int failures = 0;

void expect(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += ok ? 0 : 1;
}

bool sameBits(double a, double b)
{
    return std::memcmp(&a, &b, sizeof a) == 0;
}

// A ZIP with these members (stored, empty), made on Unix with these mode bits: just what a central directory reader
// needs (PKWARE APPNOTE 4.3).
struct Member
{
    std::string name;
    uint32_t mode = 0100644;
};
void put16(std::string& z, uint32_t v)
{
    z += static_cast<char>(v & 0xff);
    z += static_cast<char>((v >> 8) & 0xff);
}
void put32(std::string& z, uint32_t v)
{
    put16(z, v & 0xffff);
    put16(z, v >> 16);
}
std::string zipOf(const std::vector<Member>& members)
{
    std::string z, cd;
    for (const auto& m : members)
    {
        const auto offset = static_cast<uint32_t>(z.size());
        put32(z, 0x04034b50u);
        put16(z, 10), put16(z, 0), put16(z, 0), put16(z, 0), put16(z, 0);
        put32(z, 0), put32(z, 0), put32(z, 0);
        put16(z, static_cast<uint32_t>(m.name.size())), put16(z, 0);
        z += m.name;
        put32(cd, 0x02014b50u);
        put16(cd, 3u << 8 | 20), put16(cd, 10), put16(cd, 0), put16(cd, 0), put16(cd, 0), put16(cd, 0);
        put32(cd, 0), put32(cd, 0), put32(cd, 0);
        put16(cd, static_cast<uint32_t>(m.name.size())), put16(cd, 0), put16(cd, 0), put16(cd, 0), put16(cd, 0);
        put32(cd, m.mode << 16), put32(cd, offset);
        cd += m.name;
    }
    const auto cdOffset = static_cast<uint32_t>(z.size());
    z += cd;
    put32(z, 0x06054b50u);
    put16(z, 0), put16(z, 0), put16(z, static_cast<uint32_t>(members.size())), put16(z, static_cast<uint32_t>(members.size()));
    put32(z, static_cast<uint32_t>(cd.size())), put32(z, cdOffset), put16(z, 0);
    return z;
}
} // namespace

int main(int, char** argv)
{
    using Values = std::vector<std::pair<clap_id, double>>;
    // The writer: 17 significant digits, so every double reads back as itself (SPEC 7.2).
    const Values values = {{1, 0.1}, {2, 1.0 / 3.0}, {3, -2.5e-310}, {4, 123456789.123456789}, {5, 0.0}, {7, 3}};
    const std::string text = kit::writeParamsV1(values);
    Values back;
    std::string error;
    expect(kit::readParamsV1(text, back, error) && back.size() == values.size(), "write then read: " + text);
    bool bits = back.size() == values.size();
    for (std::size_t i = 0; bits && i < values.size(); ++i)
        bits = back[i].first == values[i].first && sameBits(back[i].second, values[i].second);
    expect(bits, "every value reads back as the same double");
    expect(kit::writeParamsV1({{1, std::nan("")}, {2, INFINITY}, {3, 0.5}}) == "params-v1:[[3,0.5]]",
           "non-finite values are left out");
    expect(kit::writeParamsV1({}) == "params-v1:[]", "no parameters: an empty array");

    // The reader: any JSON whitespace and number form (SPEC 7.2).
    struct Case
    {
        const char* text;
        bool ok;
        std::size_t count;
        double second;
    };
    const Case cases[] = {
        {"params-v1:[[1,0.5],[2,3]]", true, 2, 3},
        {"params-v1: [ [ 1 , 0.5 ] ,\n\t[2,\r 3] ] \n", true, 2, 3},
        {"params-v1:[[1,5E-1],[2,3e0]]", true, 2, 3},
        {"params-v1:[[1,-0],[2,-1.25e+2]]", true, 2, -125},
        {"params-v1:[[1.0,0.5],[2e0,30E-1]]", true, 2, 3},
        {"params-v1:[]", true, 0, 0},
        {"params-v1:[[1,0.5],[1.5,2]]", true, 1, 0},
        {"params-v1:[[1.0000000000000000001,0.5],[4294967294.00000001,2]]", true, 0, 0},
        {"params-v1:[[1e-9999,0.5],[-1e-9999,2]]", true, 0, 0},
        {"params-v1:[[4294967295,0.5],[4.294967296e9,2]]", true, 0, 0},
        {"params-v1:[[-1,0.5]]", true, 0, 0},
        {"params-v1:[[1,.5]]", false, 0, 0},
        {"params-v1:[[1,+5]]", false, 0, 0},
        {"params-v1:[[1,05]]", false, 0, 0},
        {"params-v1:[[1,0.5]", false, 0, 0},
        {"params-v1:[[1,0.5]]x", false, 0, 0},
        {"params-v1:[[1,0.5],[2,\"3\"]]", false, 0, 0},
        {"params-v1:[[1,NaN]]", false, 0, 0},
        {"params-v2:[]", false, 0, 0},
        {" params-v1:[]", false, 0, 0},
    };
    for (const auto& c : cases)
    {
        Values v;
        const bool ok = kit::readParamsV1(c.text, v, error);
        bool right = ok == c.ok && v.size() == c.count;
        if (right && ok && c.count >= 2)
            right = v[1].second == c.second;
        std::string shown = c.text;
        for (auto& ch : shown)
            if (ch == '\n' || ch == '\r' || ch == '\t')
                ch = ' ';
        expect(right, std::string(c.ok ? "reads " : "refuses ") + shown + (ok ? "" : " (" + error + ")"));
    }
    expect(kit::readParamsV1("params-v1:[[1200e-2,1],[0.00120e+4,2],[4294967294.000,3],[-0e-9999,4]]", back, error) &&
               back == Values{{12, 1}, {12, 2}, {CLAP_INVALID_ID - 1, 3}, {0, 4}} && error.empty(),
           "integral decimal spellings preserve their ids, including zero and the largest valid id");
    Values big;
    expect(kit::readParamsV1("params-v1:[[1,1e999]]", big, error) && big.size() == 1 && std::isinf(big[0].second),
           "1e999 reads as positive infinity before the host clamps it to the parameter's maximum");

    // A plug-in may set a locale with a decimal comma; params-v1 text stays JSON.
    const char* comma = nullptr;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "fr_FR.utf8"})
        if (std::setlocale(LC_NUMERIC, name))
        {
            comma = name;
            break;
        }
    if (comma)
    {
        Values back2;
        const std::string written = kit::writeParamsV1({{1, 0.5}});
        expect(written == "params-v1:[[1,0.5]]" && kit::readParamsV1("params-v1:[[1,0.25]]", back2, error) &&
                   back2.size() == 1 && back2[0].second == 0.25,
               std::string("params-v1 in the ") + comma + " locale: " + written);
        std::setlocale(LC_NUMERIC, "C");
    }
    else
        std::printf("skip  params-v1 with a decimal-comma locale (none installed)\n");

    // The ELF reader refuses this test program as a unit plug-in: not an ARM ELF on a desktop; under qemu an ARM
    // program (a PIE one is ET_DYN like a .clap) without clap_entry.
    {
        const auto r = check::checkUnitBinary(argv[0]);
        const bool arm = ! r.findings.empty() && r.findings[0].message == "32-bit little-endian ARM ELF";
        bool refused = false, noEntry = false;
        for (const auto& f : r.findings)
        {
            refused = refused || f.status == "FAIL";
            noEntry = noEntry || (f.status == "FAIL" && f.section == "1.2" && f.message == "clap_entry is not exported");
        }
        expect(arm ? noEntry && ! r.entry : refused && ! r.elf,
               std::string("the ELF check refuses this test program as a unit plug-in: ") +
                   (arm ? "clap_entry is not exported" : r.findings.empty() ? "" : r.findings.back().message));
    }
    const std::string notElf = "unit_tests_not_elf.clap";
    std::ofstream(notElf) << "not an ELF file";
    const auto r = check::checkUnitBinary(notElf);
    expect(! r.elf && ! r.findings.empty() && r.findings[0].status == "FAIL", "a text file: " + r.findings[0].message);
    std::remove(notElf.c_str());

    // SPEC 2.5: release ZIPs.
    struct ZipCase
    {
        const char* what;
        std::vector<Member> members;
        bool ok;
        const char* says = "";    // what a finding must contain
        const char* without = ""; // a status that no finding may have
    };
    const ZipCase zips[] = {
        // The .clap, and its data folder if any, are dragged into the stick's Plugins/ folder.
        {"dragged: a .clap and its licences", {{"Synth.clap"}, {"LICENSES.txt"}}, true, "1 other file(s)", "WARN"},
        {"dragged: a .clap, its licences and its data",
         {{"Synth.clap"}, {"LICENSES.txt"}, {"Synth/", 040755}, {"Synth/waves/saw.bin"}}, true, "support in Synth/", "WARN"},
        {"a release for updates/: with the launcher's list",
         {{"package.txt"}, {"Synth.clap"}, {"LICENSES.txt"}, {"Synth/waves/saw.bin"}}, true, "", "WARN"},
        {"a release for updates/: the list and no licences", {{"package.txt"}, {"Synth.clap"}}, false, "no LICENSES.txt"},
        {"dragged: the stick's settings", {{"Synth.clap"}, {"LICENSES.txt"}, {"data/synth.conf"}}, false,
         "a folder of the stick"},
        {"dragged: a data file named docs", {{"Synth.clap"}, {"LICENSES.txt"}, {"Synth/docs"}}, true, "", "WARN"},
        {"dragged: no licences", {{"Synth.clap"}}, false, "no LICENSES.txt"},
        {"dragged: data and no licences", {{"Synth.clap"}, {"Synth/waves/saw.bin"}}, false, "no LICENSES.txt"},
        {"dragged: licences under another name", {{"Synth.clap"}, {"LICENSE"}}, false, "beside the .clap"},
        {"dragged: an older release with its documents",
         {{"Synth.clap"}, {"Synth/", 040755}, {"Synth/docs/README.txt"}, {"Synth/waves/saw.bin"}}, true, "a separate download"},
        {"dragged: licences and a manual in the folder",
         {{"Synth.clap"}, {"LICENSES.txt"}, {"Synth/Docs/README.txt"}}, true, "a separate download"},
        {"dragged: no .clap", {{"LICENSES.txt"}, {"Synth/a"}}, false, "no .clap file at the top of the ZIP"},
        {"dragged: two .clap files", {{"A.clap"}, {"B.clap"}, {"LICENSES.txt"}}, false, "2 .clap files"},
        {"dragged: a .clap in the folder", {{"Synth/Synth.clap"}, {"LICENSES.txt"}}, false, "is in a folder"},
        {"dragged: a second .clap in the folder",
         {{"Synth.clap"}, {"Synth/docs/Other.CLAP"}, {"LICENSES.txt"}}, false, "is in a folder"},
        {"dragged: two folders",
         {{"Synth.clap"}, {"Synth/a"}, {"Synth-docs/b"}, {"LICENSES.txt"}}, false, "one folder of its own"},
        {"dragged: a manual beside the .clap", {{"Synth.clap"}, {"LICENSES.txt"}, {"README.txt"}}, false,
         "the manual is a separate download"},
        {"dragged: macOS's archive folder",
         {{"Synth.clap"}, {"Synth/a"}, {"__MACOSX/._Synth.clap"}, {"LICENSES.txt"}}, false, "is in a folder"},
        {"dragged: the user's samples",
         {{"Synth.clap"}, {"SAMPLES/kick.wav"}, {"LICENSES.txt"}}, false, "the user's audio files"},
        {"dragged: a program's folder",
         {{"Synth.clap"}, {"other-system/x"}, {"LICENSES.txt"}}, false, "a folder of the stick"},
        {"dragged: a program on its way to apps",
         {{"Synth.clap"}, {"other-app/x"}, {"LICENSES.txt"}}, false, "a folder of the stick"},
        {"dragged: a macOS bundle", {{"Synth.clap/Contents/MacOS/Synth"}, {"LICENSES.txt"}}, false, "macOS bundle"},
        {"dragged: an empty macOS bundle", {{"Synth.clap/", 040755}, {"LICENSES.txt"}}, false, "macOS bundle"},
        {"dragged: names that differ only in ASCII case",
         {{"Synth.clap"}, {"Synth/a"}, {"synth/b"}, {"LICENSES.txt"}}, false, "differ only in ASCII case"},
        // The oldest form, which unzips at the root of the stick.
        {"a .clap and its documentation folder",
         {{"Plugins/", 040755}, {"Plugins/Synth.clap"}, {"Plugins/Synth-docs/", 040755}, {"Plugins/Synth-docs/README.txt"}},
         true, "loses every other plug-in"},
        {"a .clap with shared documentation",
         {{"Plugins/Synth.clap"}, {"PluginDocs/", 040755}, {"PluginDocs/Display Name-docs/", 040755},
          {"PluginDocs/Display Name-docs/README.txt"}, {"PluginDocs/Display Name-docs/licenses/LICENSE.txt"}}, true},
        {"shared documentation and runtime files",
         {{"Plugins/Synth/Synth.clap"}, {"Plugins/Synth/data/wave.bin"}, {"PluginDocs/Synth-docs/README.txt"}}, true},
        {"a .clap in a folder of its own, with its files", {{"Plugins/Synth/Synth.clap"}, {"Plugins/Synth/data/wave.bin"}}, true},
        {"no .clap", {{"Plugins/Synth-docs/README.txt"}}, false},
        {"a .clap in PluginDocs",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/Other.CLAP"}}, false},
        {"a .clap bundle in PluginDocs",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/Other.clap/Contents/MacOS/Other"}}, false},
        {"loose documentation", {{"Plugins/Synth.clap"}, {"PluginDocs/README.txt"}}, false},
        {"a docs folder without the suffix", {{"Plugins/Synth.clap"}, {"PluginDocs/Synth/README.txt"}}, false},
        {"two docs folders",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/README.txt"}, {"PluginDocs/Other-docs/", 040755}}, false},
        {"two spellings of the docs root",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/A.txt"}, {"plugindocs/Synth-docs/B.txt"}}, false},
        {"directory mode on a file",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/README.txt", 040755}}, false},
        {"NUL in a path",
         {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/" + std::string("A\0B", 3)}}, false},
        {"colon in a runtime filename", {{"Plugins/Synth.clap"}, {"Plugins/Synth/wave:rev.bin"}}, false},
        {"trailing space in a docs folder", {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/notes /Readme"}}, false},
        {"trailing period in a filename", {{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/README."}}, false},
        {"control character in a filename", {{"Plugins/Synth.clap"}, {"Plugins/Synth/wave\n2.bin"}}, false},
        {"two .clap files", {{"Plugins/A.clap"}, {"Plugins/B/B.clap"}}, false},
        {"a .clap two folders deep", {{"Plugins/a/b/Synth.clap"}}, false},
        {"a file at the root", {{"Plugins/Synth.clap"}, {"README.txt"}}, false},
        {"another root folder", {{"Plugins/Synth.clap"}, {"__MACOSX/Plugins/._Synth.clap"}}, false},
        {"a preset in Presets/", {{"Plugins/Synth.clap"}, {"Presets/Plugins/x/p-a.preset"}}, false, "the user's presets"},
        {"a sample in Samples/", {{"Plugins/Synth.clap"}, {"Samples/Synth/kick.wav"}}, false, "the user's audio files"},
        {"the Samples/ folder on its own, in another case", {{"Plugins/Synth.clap"}, {"SAMPLES/", 040755}}, false,
         "the user's audio files"},
        {"a file directly in Plugins/", {{"Plugins/Synth.clap"}, {"Plugins/.DS_Store"}}, false},
        {"other files in two folders", {{"Plugins/Synth.clap"}, {"Plugins/A/x"}, {"Plugins/B/y"}}, false},
        {"..", {{"Plugins/Synth.clap"}, {"Plugins/Synth-docs/../../x"}}, false},
        {"a backslash", {{"Plugins\\Synth.clap"}}, false},
        {"an absolute path", {{"/Plugins/Synth.clap"}}, false},
        {"a symbolic link", {{"Plugins/Synth.clap"}, {"Plugins/Synth-docs/link", 0120777}}, false},
        {"names that differ only in ASCII case", {{"Plugins/Synth.clap"}, {"Plugins/D/a.txt"}, {"Plugins/D/A.txt"}}, false},
        {"top folders that differ only in ASCII case",
         {{"Plugins/Synth.clap"}, {"Plugins/Docs/Sub/a.txt"}, {"Plugins/docs/sub/b.txt"}}, false},
        {"nested folders that differ only in ASCII case",
         {{"Plugins/Synth.clap"}, {"Plugins/Docs/Sub/a.txt"}, {"Plugins/Docs/sub/b.txt"}}, false},
        {"folder entries that differ only in ASCII case",
         {{"Plugins/Synth.clap"}, {"Plugins/Docs/", 040755}, {"Plugins/docs/", 040755}}, false},
        {"file and folder that differ only in ASCII case",
         {{"Plugins/Synth.clap"}, {"Plugins/Docs/a"}, {"Plugins/Docs/A/", 040755}}, false},
        {"folder and file that differ only in ASCII case",
         {{"Plugins/Synth.clap"}, {"Plugins/Docs/A/", 040755}, {"Plugins/Docs/a"}}, false},
        {"a macOS bundle", {{"Plugins/Synth.clap/Contents/MacOS/Synth"}}, false},
    };
    const std::string zipPath = "unit_tests_release.zip";
    for (const auto& c : zips)
    {
        std::ofstream(zipPath, std::ios::binary) << zipOf(c.members);
        const auto findings = check::checkReleaseZip(zipPath);
        bool failed = false, said = false, unwanted = false;
        for (const auto& f : findings)
        {
            failed = failed || f.status == "FAIL";
            said = said || f.message.find(c.says) != std::string::npos;
            unwanted = unwanted || f.status == c.without;
        }
        expect(failed != c.ok && said && ! unwanted, std::string("release ZIP, ") + c.what + ": " +
                                           (findings.empty() ? "" : findings[0].message));
    }
    auto undersized = zipOf({{"Plugins/Synth.clap"}, {"PluginDocs/Synth-docs/README.txt"}});
    undersized.replace(undersized.size() - 10, 4, std::string(4, '\0')); // central directory size in the end record
    std::ofstream(zipPath, std::ios::binary) << undersized;
    const auto truncatedDirectory = check::checkReleaseZip(zipPath);
    expect(! truncatedDirectory.empty() && truncatedDirectory[0].status == "FAIL",
           "release ZIP, records exceed the declared central directory size");
    std::ofstream(zipPath, std::ios::binary) << "not a zip";
    const auto bad = check::checkReleaseZip(zipPath);
    expect(! bad.empty() && bad[0].status == "FAIL", "release ZIP, a text file: " + (bad.empty() ? "" : bad[0].message));
    std::remove(zipPath.c_str());

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
