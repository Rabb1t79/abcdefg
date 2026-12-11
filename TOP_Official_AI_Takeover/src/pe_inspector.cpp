#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "hde/hde32.h"
#include <commdlg.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {
struct Section {
    std::string name;
    uint32_t rva{};
    uint32_t virtualSize{};
    uint32_t rawOffset{};
    uint32_t rawSize{};
    uint32_t characteristics{};
};

struct Image {
    std::vector<uint8_t> bytes;
    uint32_t imageBase{};
    uint32_t imageSize{};
    uint32_t headersSize{};
    uint32_t timestamp{};
    uint16_t machine{};
    std::vector<Section> sections;

    bool range(size_t off, size_t len) const {
        return off <= bytes.size() && len <= bytes.size() - off;
    }
    bool u32(size_t off, uint32_t& out) const {
        if (!range(off, 4)) return false;
        std::memcpy(&out, bytes.data() + off, 4);
        return true;
    }
    bool vaToOffset(uint32_t va, size_t& off) const {
        if (va < imageBase) return false;
        const uint32_t rva = va - imageBase;
        if (rva < headersSize && rva < bytes.size()) {
            off = rva;
            return true;
        }
        for (const auto& s : sections) {
            const uint32_t span = (std::max)(s.virtualSize, s.rawSize);
            if (rva >= s.rva && rva - s.rva < span) {
                const uint32_t delta = rva - s.rva;
                if (delta >= s.rawSize) return false;
                off = static_cast<size_t>(s.rawOffset) + delta;
                return range(off, 1);
            }
        }
        return false;
    }
    bool rvaToOffset(uint32_t rva, size_t& off) const {
        if (rva > 0xFFFFFFFFu - imageBase) return false;
        return vaToOffset(imageBase + rva, off);
    }
    bool executableRva(uint32_t rva) const {
        for (const auto& s : sections) {
            if ((s.characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) continue;
            const uint32_t span = (std::max)(s.virtualSize, s.rawSize);
            if (rva >= s.rva && rva - s.rva < span) return true;
        }
        return false;
    }
    std::string sectionName(uint32_t rva) const {
        for (const auto& s : sections) {
            const uint32_t span = (std::max)(s.virtualSize, s.rawSize);
            if (rva >= s.rva && rva - s.rva < span) return s.name;
        }
        return "?";
    }
};

struct TypeDesc {
    uint32_t va{};
    std::string decorated;
};

struct VTable {
    uint32_t rva{};
    uint32_t colRva{};
    uint32_t offset{};
    uint32_t cdOffset{};
    uint32_t baseCount{};
    std::vector<uint32_t> slots;
    std::vector<uint32_t> codeRefs;
};

struct TypeInfo {
    TypeDesc type;
    std::vector<VTable> tables;
};

bool LoadImage(const std::wstring& path, Image& img, std::string& error) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f) { error = "Cannot open input executable."; return false; }
    f.seekg(0, std::ios::end);
    const auto length = f.tellg();
    if (length < static_cast<std::streamoff>(sizeof(IMAGE_DOS_HEADER)) ||
        length > static_cast<std::streamoff>(1024ull * 1024ull * 1024ull)) {
        error = "Input size is invalid or exceeds 1 GiB.";
        return false;
    }
    img.bytes.resize(static_cast<size_t>(length));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(img.bytes.data()), length)) {
        error = "Cannot read executable bytes.";
        return false;
    }

    IMAGE_DOS_HEADER dos{};
    if (!img.range(0, sizeof(dos))) { error = "Missing DOS header."; return false; }
    std::memcpy(&dos, img.bytes.data(), sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0) {
        error = "Invalid DOS header.";
        return false;
    }
    const size_t ntOff = static_cast<size_t>(dos.e_lfanew);
    IMAGE_FILE_HEADER fh{};
    uint32_t signature{};
    if (!img.u32(ntOff, signature) || signature != IMAGE_NT_SIGNATURE ||
        !img.range(ntOff + 4, sizeof(fh))) {
        error = "Invalid PE header.";
        return false;
    }
    std::memcpy(&fh, img.bytes.data() + ntOff + 4, sizeof(fh));
    if (fh.Machine != IMAGE_FILE_MACHINE_I386) {
        error = "The selected executable is not x86/i386.";
        return false;
    }
    const size_t optOff = ntOff + 4 + sizeof(fh);
    uint16_t magic{};
    if (!img.range(optOff, sizeof(IMAGE_OPTIONAL_HEADER32))) {
        error = "Truncated PE32 optional header.";
        return false;
    }
    std::memcpy(&magic, img.bytes.data() + optOff, sizeof(magic));
    if (magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        error = "The selected executable is not PE32.";
        return false;
    }
    IMAGE_OPTIONAL_HEADER32 oh{};
    std::memcpy(&oh, img.bytes.data() + optOff, sizeof(oh));
    img.imageBase = oh.ImageBase;
    img.imageSize = oh.SizeOfImage;
    img.headersSize = oh.SizeOfHeaders;
    img.timestamp = fh.TimeDateStamp;
    img.machine = fh.Machine;

    const size_t secOff = optOff + fh.SizeOfOptionalHeader;
    if (fh.NumberOfSections == 0 || fh.NumberOfSections > 96 ||
        !img.range(secOff, static_cast<size_t>(fh.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER))) {
        error = "Invalid PE section table.";
        return false;
    }
    for (unsigned i = 0; i < fh.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER sh{};
        std::memcpy(&sh, img.bytes.data() + secOff + i * sizeof(sh), sizeof(sh));
        Section s;
        s.name.assign(reinterpret_cast<const char*>(sh.Name),
                      strnlen(reinterpret_cast<const char*>(sh.Name), IMAGE_SIZEOF_SHORT_NAME));
        s.rva = sh.VirtualAddress;
        s.virtualSize = sh.Misc.VirtualSize;
        s.rawOffset = sh.PointerToRawData;
        s.rawSize = sh.SizeOfRawData;
        s.characteristics = sh.Characteristics;
        if (s.rawSize && !img.range(s.rawOffset, s.rawSize)) {
            error = "A PE section points outside the file.";
            return false;
        }
        img.sections.push_back(std::move(s));
    }
    if (!img.imageBase || !img.imageSize) {
        error = "Invalid PE image base/size.";
        return false;
    }
    return true;
}

bool ReadCString(const Image& img, size_t off, std::string& out, size_t maxLen = 512) {
    out.clear();
    if (!img.range(off, 1)) return false;
    for (size_t i = 0; i < maxLen && img.range(off + i, 1); ++i) {
        const uint8_t c = img.bytes[off + i];
        if (c == 0) return !out.empty();
        if (c < 0x20 || c > 0x7E) return false;
        out.push_back(static_cast<char>(c));
    }
    return false;
}

bool IsDecoratedClassName(const std::string& s) {
    return s.rfind(".?AV", 0) == 0 || s.rfind(".?AU", 0) == 0;
}

std::string FriendlyName(const std::string& decorated) {
    if (decorated.size() < 5) return decorated;
    const size_t start = 4;
    const size_t end = decorated.find("@@", start);
    if (end == std::string::npos) return decorated;
    std::string n = decorated.substr(start, end - start);
    std::replace(n.begin(), n.end(), '@', ':');
    return n;
}

std::string Sha256(const std::vector<uint8_t>& bytes) {
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    DWORD objLen = 0, got = 0;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (st >= 0) st = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                                        reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &got, 0);
    std::vector<UCHAR> object;
    if (st >= 0) {
        object.resize(objLen);
        st = BCryptCreateHash(alg, &hash, object.data(), objLen, nullptr, 0, 0);
    }
    if (st >= 0) st = BCryptHashData(hash, const_cast<PUCHAR>(bytes.data()),
                                     static_cast<ULONG>(bytes.size()), 0);
    std::vector<UCHAR> digest(32);
    if (st >= 0) st = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (st < 0) return "unavailable";
    std::ostringstream s;
    s << std::hex << std::setfill('0');
    for (UCHAR b : digest) s << std::setw(2) << static_cast<unsigned>(b);
    return s.str();
}

std::vector<TypeDesc> FindTypeDescriptors(const Image& img) {
    std::map<uint32_t, TypeDesc> found;
    for (const auto& sec : img.sections) {
        if (sec.name != ".rdata" && sec.name != ".data") continue;
        const size_t begin = sec.rawOffset;
        const size_t end = begin + sec.rawSize;
        for (size_t nameOff = begin + 8; nameOff + 8 < end; ++nameOff) {
            if (img.bytes[nameOff] != '.' || img.bytes[nameOff + 1] != '?' ||
                img.bytes[nameOff + 2] != 'A' ||
                (img.bytes[nameOff + 3] != 'V' && img.bytes[nameOff + 3] != 'U')) continue;
            std::string name;
            if (!ReadCString(img, nameOff, name) || !IsDecoratedClassName(name)) continue;
            const size_t tdOff = nameOff - 8;
            uint32_t vft{};
            // The type_info vftable may live in the CRT DLL rather than this PE.
            // Validate the pointer shape, but do not require it to map inside the image.
            if (!img.u32(tdOff, vft) || vft == 0 || (vft & 3u) != 0) continue;
            const uint32_t tdRva = sec.rva + static_cast<uint32_t>(tdOff - begin);
            const uint32_t tdVa = img.imageBase + tdRva;
            found.emplace(tdVa, TypeDesc{tdVa, std::move(name)});
        }
    }
    std::vector<TypeDesc> out;
    for (auto& kv : found) out.push_back(std::move(kv.second));
    return out;
}

bool ValidateHierarchy(const Image& img, uint32_t chdVa, uint32_t expectedTdVa, uint32_t& baseCount) {
    size_t chdOff{};
    if (!img.vaToOffset(chdVa, chdOff)) return false;
    uint32_t sig{}, attrs{}, count{}, arrayVa{};
    if (!img.u32(chdOff, sig) || !img.u32(chdOff + 4, attrs) ||
        !img.u32(chdOff + 8, count) || !img.u32(chdOff + 12, arrayVa)) return false;
    (void)attrs;
    if (sig > 1 || count == 0 || count > 128) return false;
    size_t arrayOff{};
    if (!img.vaToOffset(arrayVa, arrayOff)) return false;
    uint32_t firstBcdVa{};
    if (!img.u32(arrayOff, firstBcdVa)) return false;
    size_t bcdOff{};
    if (!img.vaToOffset(firstBcdVa, bcdOff)) return false;
    uint32_t firstTd{};
    if (!img.u32(bcdOff, firstTd) || firstTd != expectedTdVa) return false;
    baseCount = count;
    return true;
}

std::vector<uint32_t> FindCodeReferences(const Image& img, uint32_t value, size_t maxRefs = 128) {
    std::vector<uint32_t> refs;
    uint8_t needle[4]{};
    std::memcpy(needle, &value, sizeof(value));
    for (const auto& sec : img.sections) {
        if ((sec.characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || sec.rawSize < 4) continue;
        const size_t end = static_cast<size_t>(sec.rawOffset) + sec.rawSize - 4;
        for (size_t off = sec.rawOffset; off <= end; ++off) {
            if (std::memcmp(img.bytes.data() + off, needle, 4) != 0) continue;
            refs.push_back(sec.rva + static_cast<uint32_t>(off - sec.rawOffset));
            if (refs.size() >= maxRefs) return refs;
        }
    }
    return refs;
}

struct DecodedReference {
    uint32_t instructionRva{};
    std::string kind;
    std::string bytes;
};

std::string FormatInstructionBytes(const Image& img, size_t off, unsigned length) {
    std::ostringstream s;
    s << std::hex << std::uppercase << std::setfill('0');
    for (unsigned i = 0; i < length; ++i) {
        if (i) s << ' ';
        s << std::setw(2) << static_cast<unsigned>(img.bytes[off + i]);
    }
    return s.str();
}

// HDE32 linear-sweep candidates. The PE has no reliable x86 function-boundary
// metadata, so this is intentionally reported as a heuristic, not proof of CFG
// reachability. Invalid decodes advance one byte to resynchronize.
std::vector<DecodedReference> FindDecodedCodeReferences(
    const Image& img, uint32_t value, size_t maxRefs = 64) {
    std::vector<DecodedReference> refs;
    for (const auto& sec : img.sections) {
        if ((sec.characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || sec.rawSize < 15)
            continue;
        const size_t begin = sec.rawOffset;
        const size_t end = begin + sec.rawSize;
        for (size_t off = begin; off + 15 <= end;) {
            hde32s decoded{};
            const unsigned length = hde32_disasm(img.bytes.data() + off, &decoded);
            if (length == 0 || length > 15 ||
                (decoded.flags & (F_ERROR | F_ERROR_LENGTH)) != 0) {
                ++off;
                continue;
            }

            const uint32_t instructionRva =
                sec.rva + static_cast<uint32_t>(off - sec.rawOffset);
            std::string kind;

            if ((decoded.flags & F_DISP32) != 0 && decoded.disp.disp32 == value) {
                const bool absoluteAddress =
                    (decoded.flags & F_MODRM) != 0 &&
                    decoded.modrm_mod == 0 &&
                    (decoded.modrm_rm == 5 ||
                     (decoded.modrm_rm == 4 && (decoded.flags & F_SIB) != 0 &&
                      decoded.sib_base == 5));
                if (absoluteAddress) {
                    if (decoded.opcode == 0xFF && decoded.modrm_reg == 2)
                        kind = "indirect CALL through absolute memory";
                    else if (decoded.opcode == 0xFF && decoded.modrm_reg == 4)
                        kind = "indirect JMP through absolute memory";
                    else
                        kind = "absolute memory operand";
                } else {
                    kind = "base-relative disp32";
                }
            }

            if (kind.empty() && (decoded.flags & F_IMM32) != 0 &&
                decoded.imm.imm32 == value) {
                if (decoded.opcode >= 0xA0 && decoded.opcode <= 0xA3)
                    kind = "absolute moffs32 memory operand";
                else if ((decoded.flags & F_RELATIVE) != 0)
                    kind = "relative branch displacement";
                else
                    kind = "imm32 constant";
            }

            if (kind.empty() && (decoded.flags & F_RELATIVE) != 0) {
                int32_t displacement = 0;
                if ((decoded.flags & F_IMM32) != 0)
                    displacement = static_cast<int32_t>(decoded.imm.imm32);
                else if ((decoded.flags & F_IMM8) != 0)
                    displacement = static_cast<int8_t>(decoded.imm.imm8);
                const int64_t destination =
                    static_cast<int64_t>(img.imageBase) + instructionRva +
                    length + displacement;
                if (destination == static_cast<int64_t>(value)) {
                    if (decoded.opcode == 0xE8)
                        kind = "direct CALL rel32";
                    else if (decoded.opcode == 0xE9 || decoded.opcode == 0xEB)
                        kind = "direct JMP relative";
                    else if (decoded.opcode == 0x0F &&
                             decoded.opcode2 >= 0x80 && decoded.opcode2 <= 0x8F)
                        kind = "conditional branch rel32";
                    else if (decoded.opcode >= 0x70 && decoded.opcode <= 0x7F)
                        kind = "conditional branch rel8";
                    else
                        kind = "relative control-flow target";
                }
            }

            if (!kind.empty()) {
                refs.push_back({instructionRva, std::move(kind),
                                FormatInstructionBytes(img, off, length)});
                if (refs.size() >= maxRefs) return refs;
            }
            off += length;
        }
    }
    return refs;
}

std::vector<VTable> FindVTables(const Image& img, const std::vector<TypeDesc>& types) {
    std::vector<VTable> out;
    for (const auto& sec : img.sections) {
        if (sec.name != ".rdata" && sec.name != ".data") continue;
        for (size_t off = sec.rawOffset; off + 20 <= static_cast<size_t>(sec.rawOffset) + sec.rawSize; off += 4) {
            uint32_t sig{}, offset{}, cd{}, tdVa{}, chdVa{};
            if (!img.u32(off, sig) || !img.u32(off + 4, offset) ||
                !img.u32(off + 8, cd) || !img.u32(off + 12, tdVa) ||
                !img.u32(off + 16, chdVa)) continue;
            if (sig != 0 || offset > 0x100000 || cd > 0x100000) continue;
            const auto typeIt = std::find_if(types.begin(), types.end(),
                [&](const TypeDesc& t) { return t.va == tdVa; });
            if (typeIt == types.end()) continue;
            uint32_t baseCount{};
            if (!ValidateHierarchy(img, chdVa, tdVa, baseCount)) continue;
            const uint32_t colRva = sec.rva + static_cast<uint32_t>(off - sec.rawOffset);
            const uint32_t colVa = img.imageBase + colRva;

            for (const auto& refSec : img.sections) {
                if (refSec.name != ".rdata" && refSec.name != ".data") continue;
                const size_t rEnd = static_cast<size_t>(refSec.rawOffset) + refSec.rawSize;
                for (size_t refOff = refSec.rawOffset; refOff + 4 <= rEnd; refOff += 4) {
                    uint32_t pointer{};
                    if (!img.u32(refOff, pointer) || pointer != colVa) continue;
                    const uint32_t vtRva = refSec.rva + static_cast<uint32_t>(refOff - refSec.rawOffset) + 4;
                    VTable vt;
                    vt.rva = vtRva;
                    vt.colRva = colRva;
                    vt.offset = offset;
                    vt.cdOffset = cd;
                    vt.baseCount = baseCount;
                    for (uint32_t i = 0; i < 32; ++i) {
                        size_t slotOff{};
                        if (!img.rvaToOffset(vtRva + i * 4, slotOff)) break;
                        uint32_t fnVa{};
                        if (!img.u32(slotOff, fnVa) || fnVa < img.imageBase) break;
                        const uint32_t fnRva = fnVa - img.imageBase;
                        if (!img.executableRva(fnRva)) break;
                        vt.slots.push_back(fnRva);
                    }
                    if (vt.slots.empty()) continue;
                    vt.codeRefs = FindCodeReferences(img, img.imageBase + vtRva, 64);
                    if (std::none_of(out.begin(), out.end(), [&](const VTable& x) {
                        return x.rva == vt.rva && x.colRva == vt.colRva;
                    })) out.push_back(std::move(vt));
                }
            }
        }
    }
    return out;
}

std::vector<uint32_t> FindString(const Image& img, const std::string& needle, size_t maxHits = 64) {
    std::vector<uint32_t> hits;
    if (needle.empty()) return hits;
    for (const auto& sec : img.sections) {
        const size_t end = static_cast<size_t>(sec.rawOffset) + sec.rawSize;
        for (size_t off = sec.rawOffset; off + needle.size() <= end; ++off) {
            if (std::memcmp(img.bytes.data() + off, needle.data(), needle.size()) == 0) {
                hits.push_back(sec.rva + static_cast<uint32_t>(off - sec.rawOffset));
                if (hits.size() >= maxHits) return hits;
            }
        }
    }
    return hits;
}

std::string Hex(uint32_t v) {
    std::ostringstream s;
    s << "0x" << std::uppercase << std::hex << std::setw(8) << std::setfill('0') << v;
    return s.str();
}


std::string HexWindow(const Image& img, uint32_t refRva, uint32_t before = 48, uint32_t after = 128) {
    if (refRva < before) return "<range-underflow>";
    const uint32_t startRva = refRva - before;
    const size_t count = static_cast<size_t>(before) + 4u + after;
    size_t off{};
    if (!img.rvaToOffset(startRva, off) || !img.range(off, count)) return "<not-file-backed>";
    std::ostringstream s;
    s << "start=" << Hex(startRva) << " imm_offset=" << before << " bytes=";
    for (size_t i = 0; i < count; ++i) {
        if (i) s << ' ';
        s << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
          << static_cast<unsigned>(img.bytes[off + i]);
    }
    return s.str();
}

bool IsModeOrAiClass(const std::string& decorated) {
    const std::string n = FriendlyName(decorated);
    std::string lower = n;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("gamestate") != std::string::npos ||
           lower.find("statestackmachine") != std::string::npos ||
           lower.find("ctetris") != std::string::npos ||
           lower.find("initai") != std::string::npos ||
           lower.find("uinitai") != std::string::npos ||
           lower.find("single replay ai") != std::string::npos ||
           lower.find("singlereplayai") != std::string::npos ||
           lower.find("replayai") != std::string::npos;
}

std::string BuildReport(const std::wstring& path, const Image& img) {
    const auto types = FindTypeDescriptors(img);
    const auto tables = FindVTables(img, types);
    std::ostringstream out;
    out << "TOP CLIENT OFFLINE RTTI INSPECTOR - READ ONLY REPORT\n";
    out << "Input: selected locally by the user; file contents are not transmitted.\n";
    out << "File size: " << img.bytes.size() << "\n";
    out << "SHA256: " << Sha256(img.bytes) << "\n";
    out << "PE: PE32 / i386; ImageBase=" << Hex(img.imageBase)
        << "; SizeOfImage=" << Hex(img.imageSize)
        << "; TimeDateStamp=" << Hex(img.timestamp) << "\n\n";
    out << "SECTIONS\n";
    for (const auto& s : img.sections) {
        out << "  " << s.name << " RVA=" << Hex(s.rva)
            << " raw=" << Hex(s.rawOffset) << "+" << Hex(s.rawSize)
            << " flags=" << Hex(s.characteristics) << "\n";
    }
    out << "\nRTTI SUMMARY\n";
    out << "  TypeDescriptors recognized: " << types.size() << "\n";
    out << "  CompleteObjectLocator/vtable pairs recognized: " << tables.size() << "\n";
    out << "  Note: entries are static PE/RTTI candidates, not proof of runtime use.\n";
    out << "  Raw code xrefs are byte-pattern hits and may occur inside another instruction or data.\n";
    out << "  HDE32 decoded refs are linear-sweep instruction-boundary candidates; without function symbols they are not proof of reachable control flow.\n\n";

    std::map<uint32_t, std::vector<const VTable*>> byType;
    for (const auto& vt : tables) {
        size_t colOff{};
        if (!img.rvaToOffset(vt.colRva, colOff)) continue;
        uint32_t tdVa{};
        if (!img.u32(colOff + 12, tdVa)) continue;
        byType[tdVa].push_back(&vt);
    }

    out << "CLASS / VTABLE INVENTORY\n";
    for (const auto& t : types) {
        const auto it = byType.find(t.va);
        if (it == byType.end()) continue;
        out << "\nCLASS " << t.decorated << " [" << FriendlyName(t.decorated) << "]\n";
        out << "  TypeDescriptor VA=" << Hex(t.va)
            << " COL/vtable pairs=" << it->second.size() << "\n";
        for (const VTable* vt : it->second) {
            out << "  VTABLE RVA=" << Hex(vt->rva)
                << " VA=" << Hex(img.imageBase + vt->rva)
                << " COL RVA=" << Hex(vt->colRva)
                << " offset=" << Hex(vt->offset)
                << " cdOffset=" << Hex(vt->cdOffset)
                << " hierarchyBaseCount=" << vt->baseCount
                << " executableSlots=" << vt->slots.size() << "\n";
            const size_t slotsToPrint = (std::min)(vt->slots.size(), static_cast<size_t>(12));
            for (size_t i = 0; i < slotsToPrint; ++i)
                out << "    [" << i << "] " << Hex(vt->slots[i]) << "\n";
            out << "    codeImmediateRefs=" << vt->codeRefs.size();
            for (size_t i = 0; i < (std::min)(vt->codeRefs.size(), static_cast<size_t>(24)); ++i)
                out << " " << Hex(vt->codeRefs[i]);
            out << "\n";
        }
    }

    out << "\nFOCUSED MODE / AI CODE WINDOWS\n";
    out << "  Each REF is a raw immediate-value occurrence reported by the static scanner.\n";
    out << "  Bytes show 48 bytes before the 4-byte reference and 128 bytes after it.\n";
    out << "  This is context for disassembly, not proof that the reference is a constructor.\n";
    for (const auto& t : types) {
        if (!IsModeOrAiClass(t.decorated)) continue;
        const auto it = byType.find(t.va);
        if (it == byType.end()) continue;
        out << "\nCLASS " << t.decorated << "\n";
        for (const VTable* vt : it->second) {
            out << "  VTABLE_RVA=" << Hex(vt->rva)
                << " object_subobject_offset=" << Hex(vt->offset) << "\n";
            const size_t refsToPrint = (std::min)(vt->codeRefs.size(), static_cast<size_t>(12));
            for (size_t i = 0; i < refsToPrint; ++i) {
                const uint32_t ref = vt->codeRefs[i];
                out << "    RAW_REF_RVA=" << Hex(ref) << " "
                    << HexWindow(img, ref) << "\n";
            }
            const auto decodedRefs =
                FindDecodedCodeReferences(img, img.imageBase + vt->rva, 24);
            out << "    HDE32_DECODED_OPERAND_CANDIDATES=" << decodedRefs.size() << "\n";
            for (const auto& ref : decodedRefs) {
                out << "      INSN_RVA=" << Hex(ref.instructionRva)
                    << " KIND=" << ref.kind
                    << " BYTES=" << ref.bytes << "\n";
            }
        }
    }

    out << "\nFOCUSED STATE MANAGER / STACK REFERENCES\n";
    out << "  These are immediate-value references in executable PE sections.\n";
    out << "  Windows show 48 bytes before and 128 bytes after each reference.\n";
    out << "  This is static disassembly context; data structures and active stack entries still need confirmation.\n";
    const std::array<std::pair<const char*,uint32_t>,3> managerRefs={{
        {"CGameStateManage global pointer (VA 0x00591D7C)",0x00591D7C},
        {"CGameStateManage vtable (VA 0x0053AA54)",0x0053AA54},
        {"CStateStackMachine<IGameState> vtable (VA 0x0053AA4C)",0x0053AA4C}
    }};
    for (const auto& item : managerRefs) {
        const auto refs = FindCodeReferences(img,item.second,256);
        const auto decodedRefs = FindDecodedCodeReferences(img,item.second,96);
        out << "\n" << item.first << " raw_byte_hits=" << refs.size()
            << " HDE32_linear_sweep_candidates=" << decodedRefs.size() << "\n";
        for (uint32_t ref : refs)
            out << "  RAW_REF_RVA=" << Hex(ref) << " " << HexWindow(img,ref) << "\n";
        for (const auto& ref : decodedRefs) {
            out << "  DECODED_INSN_RVA=" << Hex(ref.instructionRva)
                << " KIND=" << ref.kind << " BYTES=" << ref.bytes << "\n";
        }
    }

    out << "\nAI / MODE STRING REFERENCES\n";
    for (const std::string key : {"CTetrisLuaAI", "AI_FILE_NAME", "TEST_TETRIS.LUA",
                                  "CGameState", "Marathon", "Premium", "Practice",
                                  "Single", "Battle", "Sprint", "Dig"}) {
        const auto hits = FindString(img, key);
        out << "  \"" << key << "\": " << hits.size();
        for (uint32_t rva : hits) out << " " << Hex(rva);
        out << "\n";
    }

    out << "\nFILTERED MODE-RELATED RTTI NAMES\n";
    for (const auto& t : types) {
        const std::string n = FriendlyName(t.decorated);
        const std::string lower = [&] {
            std::string x = n;
            std::transform(x.begin(), x.end(), x.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return x;
        }();
        if (lower.find("gamestate") == std::string::npos &&
            lower.find("tetris") == std::string::npos &&
            lower.find("marathon") == std::string::npos &&
            lower.find("premium") == std::string::npos &&
            lower.find("practice") == std::string::npos &&
            lower.find("battle") == std::string::npos &&
            lower.find("sprint") == std::string::npos &&
            lower.find("single") == std::string::npos &&
            lower.find("dig") == std::string::npos &&
            lower.find("ai") == std::string::npos) continue;
        out << "  " << t.decorated << " TD=" << Hex(t.va);
        const auto it = byType.find(t.va);
        out << " vtables=" << (it == byType.end() ? 0 : it->second.size()) << "\n";
    }
    out << "\nEND OF REPORT\n";
    return out.str();
}

std::wstring PickFile() {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = L"TOP client executable (tetris.exe)\0tetris.exe\0Executable files (*.exe)\0*.exe\0All files (*.*)\0*.*\0\0";
    ofn.lpstrFile = path.data();
    ofn.nMaxFile = static_cast<DWORD>(path.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    ofn.lpstrTitle = L"选择本地 TOP 测试端 tetris.exe";
    if (!GetOpenFileNameW(&ofn)) return {};
    return path.data();
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring input = PickFile();
    if (input.empty()) return 0;
    Image img;
    std::string error;
    if (!LoadImage(input, img, error)) {
        MessageBoxA(nullptr, error.c_str(), "TOP Offline Inspector", MB_OK | MB_ICONERROR);
        return 1;
    }
    const std::string report = BuildReport(input, img);
    const std::wstring output = input + L".rtti-report.txt";
    std::ofstream file(std::filesystem::path(output), std::ios::binary | std::ios::trunc);
    if (!file) {
        MessageBoxW(nullptr, L"无法在客户端目录写入报告。请将 tetris.exe 复制到可写目录后再运行。", L"TOP Offline Inspector", MB_OK | MB_ICONERROR);
        return 2;
    }
    static constexpr unsigned char bom[] = {0xEF, 0xBB, 0xBF};
    file.write(reinterpret_cast<const char*>(bom), sizeof(bom));
    file.write(report.data(), static_cast<std::streamsize>(report.size()));
    file.close();
    MessageBoxW(nullptr,
        (L"离线只读扫描完成。\n\n报告已保存到：\n" + output +
         L"\n\n本程序只读取选中的 EXE 文件，不读取游戏进程、不接触内存表，也不会上传文件。").c_str(),
        L"TOP Offline Inspector", MB_OK | MB_ICONINFORMATION);
    return 0;
}
