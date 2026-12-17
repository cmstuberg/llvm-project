//===-- PPCMachObjectWriter.cpp - PPC Mach-O Writer -----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// 32-bit PowerPC Mach-O relocations, as Apple's cctools assembler writes them
// for Mac OS X 10.5 and earlier (see <mach-o/ppc/reloc.h>):
//
//   .long sym            PPC_RELOC_VANILLA (extern, or section-relative)
//   .long a - b          PPC_RELOC_SECTDIFF / LOCAL_SECTDIFF + PAIR (scattered)
//   bl/b sym             PPC_RELOC_BR24, bc sym  PPC_RELOC_BR14 (pc-relative)
//   ha16/lo16/hi16(sym)  PPC_RELOC_HA16/LO16/HI16 + PAIR
//   ha16(a - b) ...      PPC_RELOC_HA16_SECTDIFF/... + PAIR (scattered)
//
// For the 16-bit forms the instruction holds one half of the full value and
// the PAIR entry's r_address holds the other half, so the linker can rebuild
// the 32-bit value. Their r_address is the start of the instruction.
//
// Based on the writer LLVM removed in 2020 (commit 3e851f4a688c), rewritten
// for the current MC interfaces.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/PPCFixupKinds.h"
#include "MCTargetDesc/PPCMCAsmInfo.h"
#include "MCTargetDesc/PPCMCTargetDesc.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/MachO.h"
#include "llvm/MC/MCAssembler.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCFixup.h"
#include "llvm/MC/MCMachObjectWriter.h"
#include "llvm/MC/MCSection.h"
#include "llvm/MC/MCSymbolMachO.h"
#include "llvm/MC/MCValue.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

namespace {
class PPCMachObjectWriter : public MCMachObjectTargetWriter {
public:
  PPCMachObjectWriter(bool Is64Bit, uint32_t CPUType, uint32_t CPUSubtype)
      : MCMachObjectTargetWriter(Is64Bit, CPUType, CPUSubtype) {
    setLocalDifferenceRelocationType(MachO::PPC_RELOC_LOCAL_SECTDIFF);
  }

  void recordRelocation(MachObjectWriter *Writer, MCAssembler &Asm,
                        const MCFragment *Fragment, const MCFixup &Fixup,
                        MCValue Target, uint64_t &FixedValue) override;
};
} // namespace

// struct relocation_info on a big-endian host: r_symbolnum is the top 24 bits
// of the second word, then r_pcrel, r_length, r_extern, r_type.
static MachO::any_relocation_info makeReloc(uint32_t Address,
                                            uint32_t SymbolNum, bool IsPCRel,
                                            unsigned Log2Size, bool IsExtern,
                                            unsigned Type) {
  MachO::any_relocation_info MRE;
  MRE.r_word0 = Address;
  MRE.r_word1 = (SymbolNum << 8) | (unsigned(IsPCRel) << 7) | (Log2Size << 5) |
                (unsigned(IsExtern) << 4) | (Type & 0xf);
  return MRE;
}

// struct scattered_relocation_info: same layout on either endianness.
static MachO::any_relocation_info makeScattered(uint32_t Address,
                                                unsigned Type,
                                                unsigned Log2Size,
                                                bool IsPCRel, uint32_t Value) {
  MachO::any_relocation_info MRE;
  MRE.r_word0 = MachO::R_SCATTERED | (unsigned(IsPCRel) << 30) |
                (Log2Size << 28) | ((Type & 0xf) << 24) |
                (Address & 0x00ffffff);
  MRE.r_word1 = Value;
  return MRE;
}

static void addReloc(MachObjectWriter *Writer, const MCSymbol *RelSymbol,
                     const MCSection *Sec, MachO::any_relocation_info MRE) {
  Writer->addRelocation(RelSymbol, Sec, MRE);
}

static uint32_t ha16(uint32_t V) { return ((V + 0x8000) >> 16) & 0xffff; }

void PPCMachObjectWriter::recordRelocation(MachObjectWriter *Writer,
                                           MCAssembler &Asm,
                                           const MCFragment *Fragment,
                                           const MCFixup &Fixup,
                                           MCValue Target,
                                           uint64_t &FixedValue) {
  if (is64Bit()) {
    reportError(Fixup.getLoc(), "64-bit PowerPC Mach-O relocations are not supported");
    return;
  }

  const unsigned Kind = Fixup.getKind();
  const bool IsPCRel = Fixup.isPCRel();
  const MCSection *Sec = Fragment->getParent();
  uint32_t FixupOffset = Asm.getFragmentOffset(*Fragment) + Fixup.getOffset();
  const MCSymbol *A = Target.getAddSym();
  const MCSymbol *B = Target.getSubSym();
  const auto Spec = Target.getSpecifier();

  // ---- 16-bit halves: lis/addis/la/lwz ... ha16()/lo16()/hi16() ----------
  if (Kind == PPC::fixup_ppc_half16) {
    unsigned Base;
    switch (Spec) {
    case PPC::S_LO:
      Base = MachO::PPC_RELOC_LO16;
      break;
    case PPC::S_HA:
      Base = MachO::PPC_RELOC_HA16;
      break;
    case PPC::S_HI:
      Base = MachO::PPC_RELOC_HI16;
      break;
    default:
      reportError(Fixup.getLoc(), "unsupported 16-bit relocation on Darwin");
      return;
    }
    // The relocation names the instruction, not its low halfword.
    FixupOffset &= ~uint32_t(3);
    if (!A) {
      reportError(Fixup.getLoc(), "16-bit relocation without a symbol");
      return;
    }

    uint32_t Full;          // the 32-bit value the two halves describe
    bool Scattered = false; // a - b forms
    uint32_t AValue = 0, BValue = 0;
    const MCSymbol *RelSymbol = nullptr;
    uint32_t SymbolNum = 0;

    if (B) {
      if (!A->getFragment() || !B->getFragment()) {
        reportError(Fixup.getLoc(),
                    "symbols in a 16-bit difference must be defined here");
        return;
      }
      AValue = Writer->getSymbolAddress(*A);
      BValue = Writer->getSymbolAddress(*B);
      // FixedValue is offset(A) - offset(B) + constant; make it absolute.
      Full = uint32_t(FixedValue) +
             Writer->getSectionAddress(A->getFragment()->getParent()) -
             Writer->getSectionAddress(B->getFragment()->getParent());
      Scattered = true;
    } else if (Writer->doesSymbolRequireExternRelocation(*A)) {
      RelSymbol = A;
      Full = uint32_t(FixedValue);
      if (!A->isUndefined())
        Full -= Asm.getSymbolOffset(*A); // the addend only
    } else {
      SymbolNum = A->getSection().getOrdinal() + 1;
      Full = uint32_t(FixedValue) + Writer->getSectionAddress(&A->getSection());
    }

    uint32_t Mine, Other;
    switch (Base) {
    case MachO::PPC_RELOC_LO16:
      Mine = Full & 0xffff;
      Other = Full >> 16;
      break;
    case MachO::PPC_RELOC_HA16:
      Mine = ha16(Full);
      Other = Full & 0xffff;
      break;
    default: // HI16
      Mine = Full >> 16;
      Other = Full & 0xffff;
      break;
    }
    FixedValue = Mine;

    if (Scattered) {
      if (FixupOffset > 0xffffff) {
        reportError(Fixup.getLoc(),
                    "section too large for a scattered relocation");
        return;
      }
      unsigned Type = Base == MachO::PPC_RELOC_LO16
                          ? MachO::PPC_RELOC_LO16_SECTDIFF
                      : Base == MachO::PPC_RELOC_HA16
                          ? MachO::PPC_RELOC_HA16_SECTDIFF
                          : MachO::PPC_RELOC_HI16_SECTDIFF;
      // Written in reverse order: the PAIR goes in first.
      addReloc(Writer, nullptr, Sec,
                            makeScattered(Other, MachO::PPC_RELOC_PAIR, 2,
                                          false, BValue));
      addReloc(Writer, nullptr, Sec,
                            makeScattered(FixupOffset, Type, 2, false, AValue));
      return;
    }
    addReloc(Writer, nullptr, Sec,
                          makeReloc(Other, 0, false, 2, false,
                                    MachO::PPC_RELOC_PAIR));
    addReloc(Writer, RelSymbol, Sec,
                          makeReloc(FixupOffset, SymbolNum, false, 2, false,
                                    Base));
    return;
  }

  // ---- branches: b/bl sym, bc sym -----------------------------------------
  if (Kind == PPC::fixup_ppc_br24 || Kind == PPC::fixup_ppc_brcond14) {
    unsigned Type = Kind == PPC::fixup_ppc_br24 ? MachO::PPC_RELOC_BR24
                                                : MachO::PPC_RELOC_BR14;
    if (!A || B || !IsPCRel) {
      reportError(Fixup.getLoc(), "unsupported branch relocation on Darwin");
      return;
    }
    const MCSymbol *RelSymbol = nullptr;
    uint32_t SymbolNum = 0;
    // FixedValue is offset(A) + constant - offset(fixup), all section-relative.
    if (Writer->doesSymbolRequireExternRelocation(*A)) {
      RelSymbol = A;
      if (!A->isUndefined())
        FixedValue -= Asm.getSymbolOffset(*A);
    } else {
      SymbolNum = A->getSection().getOrdinal() + 1;
      FixedValue += Writer->getSectionAddress(&A->getSection());
    }
    // The instruction holds target - instruction address.
    FixedValue -= Writer->getSectionAddress(Sec);
    addReloc(Writer, RelSymbol, Sec,
                          makeReloc(FixupOffset, SymbolNum, true, 2, false,
                                    Type));
    return;
  }

  // ---- data: .long sym, .long a - b ---------------------------------------
  if (Kind == FK_Data_4) {
    if (!A) {
      reportError(Fixup.getLoc(), "data relocation without a symbol");
      return;
    }
    if (B) {
      if (!A->getFragment() || !B->getFragment()) {
        reportError(Fixup.getLoc(),
                    "symbols in a difference must be defined in this file");
        return;
      }
      if (FixupOffset > 0xffffff) {
        reportError(Fixup.getLoc(),
                    "section too large for a scattered relocation");
        return;
      }
      uint32_t AValue = Writer->getSymbolAddress(*A);
      uint32_t BValue = Writer->getSymbolAddress(*B);
      FixedValue += Writer->getSectionAddress(A->getFragment()->getParent()) -
                    Writer->getSectionAddress(B->getFragment()->getParent());
      if (IsPCRel)
        FixedValue -= Writer->getSectionAddress(Sec);
      unsigned Type = static_cast<const MCSymbolMachO *>(A)->isExternal()
                          ? MachO::PPC_RELOC_SECTDIFF
                                      : MachO::PPC_RELOC_LOCAL_SECTDIFF;
      addReloc(Writer, nullptr, Sec,
                            makeScattered(0, MachO::PPC_RELOC_PAIR, 2, false,
                                          BValue));
      addReloc(Writer, nullptr, Sec,
                            makeScattered(FixupOffset, Type, 2, false, AValue));
      return;
    }
    if (IsPCRel) {
      reportError(Fixup.getLoc(), "pc-relative data relocation on Darwin PowerPC");
      return;
    }
    const MCSymbol *RelSymbol = nullptr;
    uint32_t SymbolNum = 0;
    if (Writer->doesSymbolRequireExternRelocation(*A)) {
      RelSymbol = A;
      if (!A->isUndefined())
        FixedValue -= Asm.getSymbolOffset(*A);
    } else {
      SymbolNum = A->getSection().getOrdinal() + 1;
      FixedValue += Writer->getSectionAddress(&A->getSection());
    }
    addReloc(Writer, RelSymbol, Sec,
                          makeReloc(FixupOffset, SymbolNum, false, 2, false,
                                    MachO::PPC_RELOC_VANILLA));
    return;
  }

  reportError(Fixup.getLoc(), "unsupported relocation on Darwin PowerPC");
}

std::unique_ptr<MCObjectTargetWriter>
llvm::createPPCMachObjectWriter(bool Is64Bit, uint32_t CPUType,
                                uint32_t CPUSubtype) {
  return std::make_unique<PPCMachObjectWriter>(Is64Bit, CPUType, CPUSubtype);
}
