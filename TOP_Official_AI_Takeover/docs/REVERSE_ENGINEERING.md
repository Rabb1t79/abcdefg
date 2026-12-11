# TO-P CHS 05: Marathon AI scheduler gate

## Binary identity

- Executable: \`tetris.exe\`
- PE: PE32 / i386
- Preferred ImageBase: \`0x00400000\`
- SizeOfImage: \`0x0019D000\`
- SHA-256: \`9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42\`

## Verified code path

The Marathon state constructor at \`0x0042DED7\` initializes the following object subobjects:

- \`[object + 0x00] = 0x00532D68\`
- \`[object + 0x34] = 0x00532D38\`
- \`[object + 0x7C] = 0\`

The secondary subobject's vtable entry at \`0x00532D3C\` points to \`0x0042D090\`. In that update method, \`ECX\` is the secondary subobject (\`object + 0x34\`), so:

- \`[this + 0x20]\` maps to \`[object + 0x54]\`, the game context used by this update path.
- \`[this + 0x3C]\` maps to \`[object + 0x70]\`, the \`CTetrisLuaAI\` pointer.
- \`[this + 0x48]\` maps to \`[object + 0x7C]\`, a gate checked before the AI scheduler call.

The relevant native block is:

\`\`\`asm
mov ecx, [esi+0x3C]
test ecx, ecx
je   skip_ai
cmp  dword ptr [esi+0x48], 0
je   skip_ai
push 0
call 0x0045A740
\`\`\`

\`0x0045A740\` is the official \`CTetrisLuaAI\` per-frame scheduler. The AI context binder at \`0x0045A3D0\` stores the game context at AI \`+0x114\`, width at \`+0xDC\`, and height at \`+0xE0\`.

## Runtime validation performed by the controller

The external controller requires all of the following before it presents an object as a candidate:

1. Exact disk SHA-256 and PE image size.
2. Loaded image bytes at \`0x0042D090\` match the checked signature.
3. \`0x00532D3C\` still points to \`0x0042D090\` in the loaded module.
4. Candidate primary vtable and secondary vtable match the version-locked addresses.
5. \`object + 0x54\` and \`object + 0x70\` are plausible pointers.
6. AI vtable matches \`0x00535C7C\`.
7. \`AI + 0x114\` equals \`object + 0x54\`.
8. AI and its bound board geometry both report 10×20.
9. The gate value is exactly 0 or 1.

The scanner only examines committed writable private-memory regions. It does not change any memory during scanning.

## Write and restore behavior

- Enable: after user confirmation, change only \`object + 0x7C\` from \`0\` to \`1\`, then read it back.
- Stop: revalidate the object and only restore the original value if the gate still equals \`1\` (or is already back to the original value).
- Emergency stop: \`Ctrl+F12\`.
- If the object is no longer valid or the gate contains an unexpected value, the tool refuses to write rather than guessing.

## What this does not prove

Static analysis proves that the update method checks this field before calling the AI scheduler. It does not prove that every TOP mode loads an AI object, that a candidate belongs to the currently visible match if multiple candidates exist, or that the full gameplay loop succeeds on every local installation. The first live run must therefore be treated as an experiment. Do not use the tool in public online play.