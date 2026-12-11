# RTTI inspector implementation note

MSVC x86 TypeDescriptor records begin with a type_info vftable pointer and a spare pointer, followed by the decorated type name. Depending on CRT linkage, that type_info vftable may reside in a runtime DLL rather than inside the selected executable. The offline inspector therefore validates that the pointer is nonzero and aligned, but does not reject a TypeDescriptor merely because that vftable pointer does not map into the selected PE.

Complete Object Locator and class hierarchy descriptor pointers are still required to map into the selected PE, and the hierarchy's first base descriptor must refer back to the candidate TypeDescriptor. Vtable slots are accepted only while their targets map to executable sections in the selected PE.

These are static-file structural filters. They reduce false positives but do not prove that a mode is active at runtime or that its scheduler invokes the official Lua AI.
