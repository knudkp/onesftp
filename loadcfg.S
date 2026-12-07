/*
 * OneSFTP - loadcfg.S : "load configuration" til Windows' indlæser
 * (c) 2026 Knud Kjølhede Petersen
 *
 * Control Flow Guard (CFG) virker kun, hvis programmet har en
 * IMAGE_LOAD_CONFIG_DIRECTORY64, der peger på CFG-tabellerne, som
 * linkeren (lld) laver. Nyere mingw-w64 (MSYS2 CLANG64) har den selv –
 * så bruges denne fil ikke (byg.sh tjekker det). Ældre mingw-w64 har
 * den ikke, og så kommer den herfra.
 *
 * DependentLoadFlags = LOAD_LIBRARY_SEARCH_SYSTEM32 (0x800): Windows
 * henter programmets faste DLL'er KUN fra System32 – aldrig fra
 * programmets egen mappe eller Overførsler (beskytter mod DLL-plantning,
 * allerede før programmets første linje kører).
 */
        .section .rdata,"dr"
        .globl  _load_config_used
        .p2align 3
_load_config_used:
        .long   0x140                           /* Size */
        .long   0                               /* TimeDateStamp */
        .short  0, 0                            /* Major/MinorVersion */
        .long   0, 0                            /* GlobalFlagsClear/Set */
        .long   0                               /* CriticalSectionDefaultTimeout */
        .quad   0, 0, 0, 0, 0, 0                /* DeCommit*, LockPrefixTable, MaxAlloc, VirtMemThreshold, AffinityMask */
        .long   0                               /* ProcessHeapFlags */
        .short  0                               /* CSDVersion */
        .short  0x0800                          /* DependentLoadFlags = LOAD_LIBRARY_SEARCH_SYSTEM32 */
        .quad   0                               /* EditList */
        .quad   0                               /* SecurityCookie (mingw bruger sin egen stak-kanariefugl) */
        .quad   0, 0                            /* SEHandlerTable/Count (kun 32-bit) */
        .quad   __guard_check_icall_fptr        /* GuardCFCheckFunctionPointer */
        .quad   __guard_dispatch_icall_fptr     /* GuardCFDispatchFunctionPointer */
        .quad   __guard_fids_table              /* GuardCFFunctionTable */
        .quad   __guard_fids_count              /* GuardCFFunctionCount */
        .long   __guard_flags                   /* GuardFlags */
        .short  0, 0                            /* CodeIntegrity.Flags/Catalog */
        .long   0, 0                            /* CodeIntegrity.CatalogOffset/Reserved */
        .quad   __guard_iat_table               /* GuardAddressTakenIatEntryTable */
        .quad   __guard_iat_count               /* GuardAddressTakenIatEntryCount */
        .quad   __guard_longjmp_table           /* GuardLongJumpTargetTable */
        .quad   __guard_longjmp_count           /* GuardLongJumpTargetCount */
        .quad   0, 0, 0, 0                      /* DynamicValueRelocTable, CHPE, GuardRF* */
        .long   0                               /* DynamicValueRelocTableOffset */
        .short  0, 0                            /* DynamicValueRelocTableSection, Reserved2 */
        .quad   0                               /* GuardRFVerifyStackPointerFunctionPointer */
        .long   0, 0                            /* HotPatchTableOffset, Reserved3 */
        .quad   0, 0                            /* EnclaveConfigurationPointer, VolatileMetadataPointer */
        .quad   __guard_eh_cont_table           /* GuardEHContinuationTable */
        .quad   __guard_eh_cont_count           /* GuardEHContinuationCount */
        .quad   0, 0, 0, 0, 0                   /* XFG*, CastGuard, GuardMemcpy */
