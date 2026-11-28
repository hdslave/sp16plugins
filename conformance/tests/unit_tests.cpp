// SPDX-License-Identifier: MIT
//
// Unit tests of the kit's own pieces: the params-v1 writer and reader (SPEC 7.2) and the ELF reader's refusals.
#include "../check/elf_check.h"
#include "kit_host.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

using namespace sixteen;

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
        {"params-v1:[[-1,0.5]]", true, 0, 0},
        {"params-v1:[[1,.5]]", false, 0, 0},
        {"params-v1:[[1,+5]]", false, 0, 0},
        {"params-v1:[[1,05]]", false, 0, 0},
        {"params-v1:[[1,0.5]", false, 0, 0},
        {"params-v1:[[1,0.5]]x", false, 0, 0},
        {"params-v1:[[1,NaN]]", false, 0, 0},
        {"params-v2:[]", false, 0, 0},
        {" params-v1:[]", false, 0, 0},
    };
    for (const auto& c : cases)
    {
        Values v;
        uint32_t skipped = 0;
        const bool ok = kit::readParamsV1(c.text, v, error, &skipped);
        bool right = ok == c.ok && (! ok || v.size() == c.count);
        if (right && ok && c.count >= 2)
            right = v[1].second == c.second;
        std::string shown = c.text;
        for (auto& ch : shown)
            if (ch == '\n' || ch == '\r' || ch == '\t')
                ch = ' ';
        expect(right, std::string(c.ok ? "reads " : "refuses ") + shown + (ok ? "" : " (" + error + ")"));
    }
    Values big;
    expect(kit::readParamsV1("params-v1:[[1,1e999]]", big, error) && big.size() == 1 && std::isinf(big[0].second),
           "1e999 reads as infinity (a reader then skips it like any non-finite value)");

    // The ELF reader refuses what is not a 32-bit ARM ELF.
    {
        const auto r = check::checkUnitBinary(argv[0]);
        bool refused = false;
        for (const auto& f : r.findings)
            refused = refused || f.status == "FAIL";
        expect(refused && ! r.elf, std::string("the ELF check refuses this test program as a unit plug-in: ") +
                                       (r.findings.empty() ? "" : r.findings.back().message));
    }
    const std::string notElf = "unit_tests_not_elf.clap";
    std::ofstream(notElf) << "not an ELF file";
    const auto r = check::checkUnitBinary(notElf);
    expect(! r.elf && ! r.findings.empty() && r.findings[0].status == "FAIL", "a text file: " + r.findings[0].message);
    std::remove(notElf.c_str());

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
