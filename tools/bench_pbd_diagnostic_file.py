"""Measure diagnostic row accounting against a counting backend, without emulator or disk writes."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = r'''
#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include <chrono>
#include <iostream>
#include <vector>

struct counter
{
    inline static std::size_t bytes = 0;
    bool open(const std::string&, bool) { return true; }
    void close() {}
    __declspec(noinline) std::size_t write(const void*, std::size_t size) { bytes += size; return size; }
};

int main()
{
    constexpr std::size_t rows = 500000;
    constexpr std::string_view row = "{\"type\":\"tick\",\"index\":100,\"fight\":true}\n";
    std::vector<double> raw, bounded;
    const auto measure = [&](auto& sink) {
        const auto begin = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < rows; ++i)
            if (sink.write(row.data(), row.size()) != row.size()) return -1.0;
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / rows;
    };
    for (unsigned pass = 0; pass < 9; ++pass)
    {
        std::array<std::uint64_t, 5> limits;
        limits.fill(std::uint64_t{1} << 50);
        auto budget = std::make_shared<pbd::diagnostics::budget>(limits, false);
        counter backend;
        pbd::diagnostics::bounded_file<counter> file;
        if (!file.open("bench/update-inputs.jsonl", false, budget, limits[0])) return 1;
        const auto a = measure(backend), b = measure(file);
        if (a < 0 || b < 0) return 2;
        if (pass) { raw.push_back(a); bounded.push_back(b); }
    }
    // Each pass writes every row once to each sink, including the warmup.
    if (counter::bytes != 2 * 9 * rows * row.size()) return 3;
    std::sort(raw.begin(), raw.end());
    std::sort(bounded.begin(), bounded.end());
    std::cout << "rows_per_sample=" << rows << " row_bytes=" << row.size()
        << " samples=8 compiler=MSVC_O2 raw_ns=" << raw[4]
        << " bounded_ns=" << bounded[4] << " accounting_ns=" << bounded[4] - raw[4]
        << " observed_bytes=" << counter::bytes << '\n';
}
'''


def main():
    env = os.environ.copy()
    compiler = shutil.which("cl")
    if not compiler:
        roots = [Path("C:/Program Files/Microsoft Visual Studio"), Path("C:/Program Files (x86)/Microsoft Visual Studio")]
        scripts = [p for root in roots if root.exists() for p in root.glob("*/*/VC/Auxiliary/Build/vcvars64.bat")]
        if not scripts:
            raise RuntimeError("Visual Studio C++ tools are required")
        setup = subprocess.run('cmd /d /s /c "call "' + str(scripts[0]) + '" >nul && set"',
                               capture_output=True, text=True, check=True)
        for line in setup.stdout.splitlines():
            key, sep, value = line.partition("=")
            if sep and key:
                env[key] = value
        compiler = shutil.which("cl", path=env.get("Path", env.get("PATH")))
    with tempfile.TemporaryDirectory(prefix="pbd-diagnostic-bench-", dir=ROOT) as temp:
        source, binary = Path(temp) / "bench.cpp", Path(temp) / "bench.exe"
        source.write_text(SOURCE, encoding="utf-8")
        pbd = ROOT / "rpcs3/Emu/PBD"
        done = subprocess.run([compiler, "/nologo", "/O2", "/EHsc", "/std:c++20", f"/I{ROOT / 'rpcs3'}",
                               str(source), str(pbd / "platform/pbd_environment.cpp"),
                               str(pbd / "core/session/pbd_environment_snapshot.cpp"),
                               str(pbd / "core/session/pbd_diagnostic_budget.cpp"), f"/Fe:{binary}"], cwd=temp, env=env,
                              capture_output=True, text=True, timeout=90)
        if done.returncode:
            raise RuntimeError(done.stdout + done.stderr)
        result = subprocess.run([str(binary)], cwd=temp, capture_output=True, text=True, check=True, timeout=30)
        print(result.stdout.strip())


if __name__ == "__main__":
    main()
