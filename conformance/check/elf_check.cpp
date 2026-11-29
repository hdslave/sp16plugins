// SPDX-License-Identifier: MIT
#include "elf_check.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

namespace sp16plugins::check
{
namespace
{
// ELF constants (System V gABI, ARM ELF ABI).
constexpr uint16_t ET_DYN = 3, EM_ARM = 40;
constexpr uint32_t SHT_DYNSYM = 11, SHT_DYNAMIC = 6, SHT_GNU_VERNEED = 0x6ffffffe, SHT_GNU_VERSYM = 0x6fffffff;
constexpr uint32_t SHT_ARM_ATTRIBUTES = 0x70000003;
constexpr int32_t DT_NULL = 0, DT_NEEDED = 1, DT_TEXTREL = 22;
constexpr uint32_t EF_ARM_EABIMASK = 0xFF000000u, EF_ARM_EABI_VER5 = 0x05000000u;
constexpr uint32_t EF_ARM_ABI_FLOAT_SOFT = 0x200u, EF_ARM_ABI_FLOAT_HARD = 0x400u;

class Bytes
{
  public:
    explicit Bytes(std::vector<uint8_t> d) : d_(std::move(d)) {}
    std::size_t size() const { return d_.size(); }
    bool has(uint64_t off, uint64_t n) const { return off <= d_.size() && n <= d_.size() - off; }
    uint8_t u8(uint64_t o) const { return has(o, 1) ? d_[o] : 0; }
    uint16_t u16(uint64_t o) const { return has(o, 2) ? static_cast<uint16_t>(d_[o] | d_[o + 1] << 8) : 0; }
    uint32_t u32(uint64_t o) const
    {
        return has(o, 4) ? static_cast<uint32_t>(d_[o]) | static_cast<uint32_t>(d_[o + 1]) << 8 |
                               static_cast<uint32_t>(d_[o + 2]) << 16 | static_cast<uint32_t>(d_[o + 3]) << 24
                         : 0;
    }
    std::string str(uint64_t o, uint64_t end) const
    {
        std::string s;
        for (; o < end && o < d_.size() && d_[o]; ++o)
            s.push_back(static_cast<char>(d_[o]));
        return s;
    }

  private:
    std::vector<uint8_t> d_;
};

struct Section
{
    uint32_t name, type, offset, size, link, info, entsize;
};

// "GLIBC_2.13" -> (2, 13, 0); false for other names.
bool glibcVersion(const std::string& name, int& major, int& minor, int& patch)
{
    major = minor = patch = 0;
    return name.rfind("GLIBC_", 0) == 0 && std::sscanf(name.c_str() + 6, "%d.%d.%d", &major, &minor, &patch) >= 2;
}

uint64_t uleb(const Bytes& b, uint64_t& o, uint64_t end)
{
    uint64_t v = 0;
    int shift = 0;
    while (o < end)
    {
        const uint8_t c = b.u8(o++);
        if (shift < 64)
            v |= static_cast<uint64_t>(c & 0x7f) << shift;
        shift += 7;
        if (! (c & 0x80))
            break;
    }
    return v;
}

// The file-scope "aeabi" build attributes of .ARM.attributes (ARM IHI 0045).
bool armAttributes(const Bytes& b, const Section& s, std::map<uint64_t, uint64_t>& out)
{
    uint64_t o = s.offset;
    const uint64_t end = static_cast<uint64_t>(s.offset) + s.size;
    if (! b.has(s.offset, s.size) || b.u8(o) != 'A')
        return false;
    ++o;
    while (o + 4 <= end)
    {
        const uint32_t len = b.u32(o);
        if (len < 4 || o + len > end)
            return false;
        const uint64_t subEnd = o + len;
        uint64_t p = o + 4;
        const std::string vendor = b.str(p, subEnd);
        p += vendor.size() + 1;
        while (vendor == "aeabi" && p + 5 <= subEnd)
        {
            const uint8_t tag = b.u8(p);
            const uint32_t size = b.u32(p + 1);
            if (size < 5 || p + size > subEnd)
                return false;
            const uint64_t attrEnd = p + size;
            uint64_t q = p + 5;
            if (tag == 1) // Tag_File
                while (q < attrEnd)
                {
                    const uint64_t t = uleb(b, q, attrEnd);
                    const bool text = t == 4 || t == 5 || t == 67 || (t > 32 && (t & 1));
                    if (t == 32) // Tag_compatibility: ULEB flag, then a string
                    {
                        uleb(b, q, attrEnd);
                        q += b.str(q, attrEnd).size() + 1;
                    }
                    else if (text)
                        q += b.str(q, attrEnd).size() + 1;
                    else
                        out[t] = uleb(b, q, attrEnd);
                }
            p = attrEnd;
        }
        o = subEnd;
    }
    return true;
}
} // namespace

ElfReport checkUnitBinary(const std::string& path)
{
    ElfReport r;
    auto add = [&r](const char* status, const char* section, std::string message)
    { r.findings.push_back({status, section, std::move(message)}); };

    std::ifstream f(path, std::ios::binary);
    if (! f)
    {
        add("FAIL", "1.3", "cannot read the file (a .clap for the unit is one ELF file, not a bundle)");
        return r;
    }
    const Bytes b(std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
    if (! b.has(0, 52) || b.u8(0) != 0x7f || b.u8(1) != 'E' || b.u8(2) != 'L' || b.u8(3) != 'F')
    {
        add("FAIL", "1.3", "not an ELF file");
        return r;
    }
    const uint8_t cls = b.u8(4), data = b.u8(5);
    const uint16_t type = b.u16(16), machine = b.u16(18);
    if (cls != 1 || data != 1)
    {
        add("FAIL", "1.3", std::string("ELF class ") + (cls == 2 ? "64-bit" : "unknown") +
                               (data == 1 ? "" : ", not little-endian") + " (SPEC 1.3: a 32-bit ARM ELF)");
        return r;
    }
    if (machine != EM_ARM)
    {
        add("FAIL", "1.3", "ELF machine " + std::to_string(machine) + ", not ARM (40)");
        return r;
    }
    add("PASS", "1.3", "32-bit little-endian ARM ELF");
    if (type != ET_DYN)
        add("FAIL", "1.3", "ELF type " + std::to_string(type) + ", not a shared object (ET_DYN)");
    r.elf = type == ET_DYN;

    const uint32_t flags = b.u32(36);
    if ((flags & EF_ARM_EABIMASK) == EF_ARM_EABI_VER5)
        add("PASS", "1.3", "EABI version 5");
    else
    {
        char text[96];
        std::snprintf(text, sizeof text, "EABI version %u in e_flags 0x%08x (SPEC 1.3: version 5)",
                      static_cast<unsigned>(flags >> 24), static_cast<unsigned>(flags));
        add("FAIL", "1.3", text);
    }
    if (flags & EF_ARM_ABI_FLOAT_HARD)
        add("FAIL", "1.3", "the ELF header's hard-float flag (EF_ARM_ABI_FLOAT_HARD) is set (SPEC 1.3: softfp)");
    else
        add("PASS", "1.3", std::string("no hard-float flag") + (flags & EF_ARM_ABI_FLOAT_SOFT ? " (soft-float flag set)" : ""));

    // Sections.
    const uint32_t shoff = b.u32(32);
    const uint16_t shentsize = b.u16(46), shnum = b.u16(48);
    std::vector<Section> sections;
    if (shoff && shentsize >= 40 && b.has(shoff, static_cast<uint64_t>(shentsize) * shnum))
        for (uint16_t i = 0; i < shnum; ++i)
        {
            const uint64_t o = shoff + static_cast<uint64_t>(i) * shentsize;
            sections.push_back({b.u32(o), b.u32(o + 4), b.u32(o + 16), b.u32(o + 20), b.u32(o + 24), b.u32(o + 28),
                                b.u32(o + 36)});
        }
    if (sections.empty())
    {
        add("FAIL", "1.3", "no section headers: the dynamic symbols, versions and libraries cannot be checked");
        return r;
    }
    auto findType = [&](uint32_t t) -> const Section*
    {
        for (const auto& s : sections)
            if (s.type == t)
                return &s;
        return nullptr;
    };
    auto strtab = [&](uint32_t link, uint32_t off)
    {
        if (link >= sections.size())
            return std::string{};
        const auto& s = sections[link];
        return b.str(static_cast<uint64_t>(s.offset) + off, static_cast<uint64_t>(s.offset) + s.size);
    };

    // Build attributes: the float calling convention and the architecture.
    if (const Section* attr = findType(SHT_ARM_ATTRIBUTES))
    {
        std::map<uint64_t, uint64_t> a;
        if (! armAttributes(b, *attr, a))
            add("WARN", "1.3", "could not read .ARM.attributes");
        else
        {
            const uint64_t vfpArgs = a.count(28) ? a[28] : 0;
            if (vfpArgs == 1)
                add("FAIL", "1.3", "Tag_ABI_VFP_args = VFP registers: the hard-float calling convention (SPEC 1.3: softfp)");
            else
                add("PASS", "1.3", "build attributes: soft-float calling convention (Tag_ABI_VFP_args " +
                                       std::to_string(vfpArgs) + ")");
            // The unit's i.MX6 has Cortex-A9 cores: ARMv7-A, VFPv3 (D32) and NEON, no VFPv4 (FMA) and no ARMv8.
            static const char* const archNames[] = {"pre-v4", "v4", "v4T", "v5T", "v5TE", "v5TEJ", "v6", "v6KZ",
                                                    "v6T2", "v6K", "v7", "v6-M", "v6S-M", "v7E-M", "v8-A", "v8-R",
                                                    "v8-M.baseline", "v8-M.mainline"};
            const uint64_t arch = a.count(6) ? a[6] : 0, fp = a.count(10) ? a[10] : 0, simd = a.count(12) ? a[12] : 0;
            const uint64_t divUse = a.count(44) ? a[44] : 0; // Tag_DIV_use: 2 = allowed in ARMv7-A (ARMv7VE, not Cortex-A9)
            const std::string archName = arch < 18 ? archNames[arch] : "#" + std::to_string(arch);
            std::string cpu = "CPU arch " + archName + ", FP arch " + std::to_string(fp) + ", Advanced SIMD " +
                              std::to_string(simd) + (divUse == 2 ? ", integer divide (ARMv7VE)" : "");
            // SPEC 1.3: VFPv4 (fused multiply-add), ARMv7VE hardware integer divide (SDIV/UDIV) and ARMv8 instructions
            // are not allowed on Cortex-A9. The build attributes say what the compiler was allowed to use; the
            // instructions themselves are not scanned.
            if (arch > 10 || fp > 4 || simd > 1 || divUse == 2)
                add("FAIL", "1.3",
                    cpu + ": built for more than the unit's Cortex-A9 (ARMv7-A, VFPv3, NEONv1): VFPv4, integer divide or "
                          "ARMv8 code may be in it");
            else
                add("PASS", "1.3", cpu + ": within ARMv7-A, VFPv3 and NEON (from the build attributes; instructions not scanned)");
        }
    }
    else
        add("WARN", "1.3",
            "no .ARM.attributes section: the float ABI is known only from the ELF header, and whether the code uses VFPv4 "
            "or ARMv8 instructions cannot be told (instructions are not scanned)");

    // Libraries.
    std::set<std::string> needed;
    bool textrel = false;
    if (const Section* dyn = findType(SHT_DYNAMIC))
        for (uint64_t o = dyn->offset; o + 8 <= static_cast<uint64_t>(dyn->offset) + dyn->size; o += 8)
        {
            const auto tag = static_cast<int32_t>(b.u32(o));
            if (tag == DT_NULL)
                break;
            if (tag == DT_NEEDED)
                needed.insert(strtab(dyn->link, b.u32(o + 4)));
            if (tag == DT_TEXTREL)
                textrel = true;
        }
    else
        add("FAIL", "1.3", "no dynamic section");
    // SPEC 1.3 (0.2): ld-linux.so.3, the dynamic loader, provides __tls_get_addr for thread-local storage, which a
    // statically linked C++ runtime uses.
    static const std::set<std::string> allowed = {"libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2",
                                                  "librt.so.1", "ld-linux.so.3"};
    std::string list, extra;
    for (const auto& n : needed)
    {
        list += (list.empty() ? "" : ", ") + n;
        if (! allowed.count(n))
            extra += (extra.empty() ? "" : ", ") + n;
    }
    if (extra.empty())
        add("PASS", "1.3", "needs only listed libraries: " + (list.empty() ? std::string("none") : list));
    else
        add("FAIL", "1.3", "needs " + extra + " (SPEC 1.3: only libc, libm, libpthread, libdl, librt, ld-linux; C++ runtime static)");
    if (textrel)
        add("INFO", "1.3", "has text relocations (DT_TEXTREL)");

    // Symbols and their versions.
    const Section* dynsym = findType(SHT_DYNSYM);
    if (! dynsym || dynsym->entsize < 16)
    {
        add("FAIL", "1.2", "no dynamic symbol table");
        return r;
    }
    const uint32_t count = dynsym->size / dynsym->entsize;
    std::map<uint16_t, std::string> versionNames; // version index -> name, for needed versions
    if (const Section* vn = findType(SHT_GNU_VERNEED))
    {
        uint64_t o = vn->offset;
        for (uint32_t n = 0; n < vn->info && b.has(o, 16); ++n)
        {
            const uint16_t cnt = b.u16(o + 2);
            uint64_t a = o + b.u32(o + 8);
            for (uint16_t k = 0; k < cnt && b.has(a, 16); ++k)
            {
                versionNames[static_cast<uint16_t>(b.u16(a + 6) & 0x7fff)] = strtab(vn->link, b.u32(a + 8));
                const uint32_t next = b.u32(a + 12);
                if (! next)
                    break;
                a += next;
            }
            const uint32_t next = b.u32(o + 12);
            if (! next)
                break;
            o += next;
        }
    }
    const Section* versym = findType(SHT_GNU_VERSYM);
    std::map<std::string, std::vector<std::string>> tooNew; // version -> symbols
    std::vector<std::string> unversioned;                   // undefined GLOBAL symbols without a version
    bool entryOk = false;
    std::string entryProblem = "clap_entry is not exported";
    for (uint32_t i = 1; i < count; ++i)
    {
        const uint64_t o = dynsym->offset + static_cast<uint64_t>(i) * dynsym->entsize;
        const std::string name = strtab(dynsym->link, b.u32(o));
        const uint32_t size = b.u32(o + 8);
        const uint8_t info = b.u8(o + 12), other = b.u8(o + 13);
        const uint16_t shndx = b.u16(o + 14);
        const int bind = info >> 4, stype = info & 0xf, vis = other & 3;
        if (shndx == 0) // undefined: an import
        {
            const uint16_t v = versym ? b.u16(versym->offset + static_cast<uint64_t>(i) * 2) & 0x7fff : 0;
            // SPEC 1.3: only undefined weak symbols may lack a version (0 local, 1 global: none).
            if (bind == 1 && v <= 1 && ! name.empty())
                unversioned.push_back(name);
            if (versym)
            {
                const auto it = versionNames.find(v);
                int ma, mi, pa;
                if (it != versionNames.end() && glibcVersion(it->second, ma, mi, pa) && (ma > 2 || (ma == 2 && mi > 13)))
                    tooNew[it->second].push_back(name);
                else if (it != versionNames.end() && it->second == "GLIBC_PRIVATE")
                    tooNew[it->second].push_back(name);
            }
            continue;
        }
        if ((bind != 1 && bind != 2 && bind != 10) || (vis != 0 && vis != 3) || stype == 3 || stype == 4)
            continue;
        if (name == "clap_entry")
        {
            if (stype != 1)
                entryProblem = "clap_entry is exported but is not a data object";
            else if (size < 24)
                entryProblem = "clap_entry is " + std::to_string(size) + " bytes (a clap_plugin_entry_t is 24 on ARM)";
            else
                entryOk = true;
            continue;
        }
        r.exports.push_back(name);
    }
    r.entry = entryOk;
    if (entryOk)
        add("PASS", "1.2", "exports clap_entry");
    else
        add("FAIL", "1.2", entryProblem);

    std::set<std::string> versionsUsed;
    for (const auto& [index, name] : versionNames)
        versionsUsed.insert(name);
    std::string newest = "none";
    int bestMa = 0, bestMi = 0, bestPa = 0;
    for (const auto& v : versionsUsed)
    {
        int ma, mi, pa;
        if (glibcVersion(v, ma, mi, pa) && std::make_tuple(ma, mi, pa) > std::make_tuple(bestMa, bestMi, bestPa))
        {
            bestMa = ma, bestMi = mi, bestPa = pa;
            newest = v;
        }
    }
    if (! unversioned.empty())
    {
        std::string names;
        for (std::size_t k = 0; k < unversioned.size() && k < 6; ++k)
            names += (k ? ", " : "") + unversioned[k];
        if (unversioned.size() > 6)
            names += ", ...";
        add("FAIL", "1.3",
            std::to_string(unversioned.size()) + " undefined global symbol(s) without a version (" + names +
                "); SPEC 1.3: only undefined weak symbols may lack one, the unit's libraries version theirs");
    }
    if (tooNew.empty())
        add("PASS", "1.3", "glibc symbol versions <= 2.13 (newest needed: " + newest + ")");
    for (const auto& [version, symbols] : tooNew)
    {
        std::string names;
        for (std::size_t k = 0; k < symbols.size() && k < 6; ++k)
            names += (k ? ", " : "") + symbols[k];
        if (symbols.size() > 6)
            names += ", ...";
        add("FAIL", "1.3", "needs " + version + " (" + names + "); SPEC 1.3: no glibc symbol newer than 2.13");
    }
    std::sort(r.exports.begin(), r.exports.end());
    return r;
}

} // namespace sp16plugins::check
