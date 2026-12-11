# Local offline TOP client inspection

`TOP_Client_Inspector.exe` is an offline static PE inspector. It opens only the file selected in the Windows file picker. It does not open a TOP process, read process memory, consume a memory table, contact a server, or upload data.

The report records the PE identity and section layout, recognized MSVC x86 TypeDescriptors, validated Complete Object Locator / vtable candidates, executable vtable slots, code-section immediate references to vtable addresses, and selected AI/mode strings.

The inventory is heuristic:
- A TypeDescriptor or vtable candidate proves only that the corresponding metadata exists in the file.
- A code immediate reference is not automatically a constructor assignment.
- A class name is not proof that the class is instantiated by a particular single-player mode.
- A vtable is not proof that the official Lua AI is created, initialized, bound to the active context, or called by that mode's frame scheduler.

Use the report to guide subsequent manual disassembly and control-flow validation. Do not enable a new mode based on class-name matching alone.

The report is created beside the selected executable as `tetris.exe.rtti-report.txt`. The user should share it only if the applicable test-client rules allow sharing static PE metadata. No original executable, runtime memory, or memory table is transmitted by this utility.
