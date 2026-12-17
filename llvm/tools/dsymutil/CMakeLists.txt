set(LLVM_TARGET_DEFINITIONS Options.td)
tablegen(LLVM Options.inc -gen-opt-parser-defs)
add_public_tablegen_target(DsymutilTableGen)

set(LLVM_LINK_COMPONENTS
  AllTargetsCodeGens
  AllTargetsDescs
  AllTargetsInfos
  AsmPrinter
  BitReader
  BitStreamReader
  CodeGen
  CodeGenTypes
  DWARFLinker
  DWARFLinkerClassic
  DWARFLinkerParallel
  DebugInfoDWARF
  DebugInfoDWARFLowLevel
  MC
  Object
  Option
  Remarks
  Support
  Target
  TargetParser
  )

add_llvm_tool(dsymutil
  dsymutil.cpp
  BinaryHolder.cpp
  CFBundle.cpp
  DebugMap.cpp
  DwarfLinkerForBinary.cpp
  MachODebugMapParser.cpp
  MachOUtils.cpp
  Reproducer.cpp
  RelocationMap.cpp
  SwiftModule.cpp

  DEPENDS
  intrinsics_gen
  ${tablegen_deps}
  DsymutilTableGen
  GENERATE_DRIVER
  )

# Not on a PowerPC (Mac OS X 10.5) host: there CoreFoundation loads Apple's
# libstdc++, which clashes with the GCC one LLVM is built against.
if(APPLE AND NOT LLVM_TOOL_LLVM_DRIVER_BUILD AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(powerpc|ppc)")
  target_link_libraries(dsymutil PRIVATE "-framework CoreFoundation")
endif()

# target_link_libraries(dsymutil PRIVATE ${LLVM_ATOMIC_LIB})
