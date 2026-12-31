# Native build family

Windows and Linux executables built from one native tree share a family. Their
executable hashes remain separate local integrity identities. A family never
authenticates executable bytes: the package signs both its family and its own
executable SHA-256, and the launcher verifies that signature and those bytes.

The family is SHA-256 of this UTF-8 text, with LF separators and a final LF:

```
pbd-native-family-v1
<git HEAD^{tree}, 40 lowercase hexadecimal digits>
<SESSION_RULES_VERSION, decimal>
<input_version>,<custom_input_version>
<replay format>:<version>:draft-<draftRevision>
```

`tools/pbd_build_family.cmake` reads the source tree and actual native
peer protocol constants. `tools/pbd_build_family.json` records the session rules
and replay format; package verification checks these against the launcher and
native replay reader. CMake and MSBuild run the same generator before compiling.
The ignored generated header is outside the source tree identity, avoiding a
self-reference. The complete NUL-terminated
`PBD_NATIVE_FAMILY_V1_<family>_<tree>` marker is retained in the executable through
its startup identity log. The launcher reads it without starting the emulator.

A different source tree changes the family. A different compiler or OS can change the executable hash without changing the family.

For a local build, tracked changes (including edits in submodules) and non-ignored untracked paths in the main
repository enter a substitute tree ID. Git ignores untracked files inside submodules for this check.
Package signing requires the committed tree. Release builds (`PBD_RELEASE_BUILD` or `PbdReleaseBuild`) reject local changes.
