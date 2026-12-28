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

Committing any native change changes the tree and therefore the family. Compiler
and OS differences change the executable SHA-256 while preserving the family.

Source with edits or untracked files cannot claim a committed tree's family. Its
marker carries, in place of the tree, a SHA-1 over the committed tree, the edits
and the untracked files. That family matches only a build of the same changes, and
package signing, which expects the committed tree, refuses it. `PBD_RELEASE_BUILD`
(CMake) and `PbdReleaseBuild` (MSBuild) refuse to build such source. Edits inside
submodules count; untracked files there are build output and do not.
