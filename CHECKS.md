# Checks

`.github/workflows/pbd-checks.yml` runs the fork's checks on every push and pull request. Upstream's `rpcs3.yml`
runs beside it unchanged; its Linux and Windows jobs build RPCS3 and run `rpcs3_test` on pull requests.

Run the commands from the repository root. The Python checks need Python 3.12; the compiled probes need CMake, Ninja
and a C++20 compiler (`cl` from an x64 Visual Studio developer prompt, or `c++`).

| Command | What it checks | CI job |
|---|---|---|
| `python tools/pbd_check_format.py` | clang-format 20.1.8 on the C++ files the fork adds | C++ formatting |
| `python tools/pbd_check_format.py --changed <base>` | Formatting of the lines a change touches | C++ formatting (pull requests) |
| `python -m unittest discover -s tools -p "test_pbd_check_core.py"` | The core checker itself | Core include and name checks |
| `python tools/pbd_check_core.py` | Allowed includes and emulator names in `rpcs3/Emu/PBD/core`; Windows calls in PBD code outside `platform/` | Core include and name checks |
| `python tools/pbd_check_core.py --changed <base>` | Windows calls added to upstream files | Core include and name checks |
| `python tools/pbd_platform_dependencies.py --check` | [platform-dependencies.md](docs/platform-dependencies.md) matches the source | Core include and name checks |
| `cmake -S core -B build/core -G Ninja -DCMAKE_BUILD_TYPE=Release -DPBD_CORE_ZSTD_LIBRARY=<libzstd>`, `cmake --build build/core`, `ctest --test-dir build/core --output-on-failure` | Every core header compiles alone, the example host links, the core tests pass ([core-target.md](docs/core-target.md)) | Core target builds |
| `rpcs3_emu` with `-DPBD_DIAGNOSTIC_BUILD=ON` | The diagnostic flavour compiles | Diagnostic flavour compiles |
| `python -m unittest discover -s tools -p "test_atrac_failure.py"` | ATRAC packet export and the concealment policy, compiled for both host branches | Policy probes and build identity |
| `python -m unittest discover -s tools -p "test_gcm_timestamp.py"` | GCM timestamp policy, compiled for both host branches | Policy probes and build identity |
| `python -B -m unittest test_pbd_build_family test_pbd_native_projects` (in `tools`) | Build identity of the linked program and the native test inputs | Policy probes and build identity |
| `python -B -m unittest discover -s tools -p "test_freeze_probe.py"` | Five standalone freeze-probe programs | Policy probes and build identity |
| `python tools/pbd_check_core.py --compile` | Each core header parses alone under MSVC `/Zs` | Local, Windows |
| `rpcs3_test --gtest_filter=Pbd*` | The native suites in `rpcs3/tests/pbd` | Upstream `rpcs3.yml`, pull requests |

`<base>` is the commit the change starts from; CI passes the pull-request base or the previous push.

## Before a change lands

- Run the native suites for the code it touches.
- A change to online execution also needs a two-PC match with confirmed-frame hash checks on both sides.
- Regenerate SOURCE.md from the staged tree with `python tools/pbd_source_md.py --staged`.
- Update [ARCHITECTURE.md](ARCHITECTURE.md) when an entry point or contract changes.

[CONTRIBUTING.md](.github/CONTRIBUTING.md) covers reports, patches and naming. [KNOWN-DEBT.md](KNOWN-DEBT.md) lists
open structural work.
