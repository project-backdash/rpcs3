"""Compile the production GCM timestamp policy for each host branch without linking the graphics module."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "rpcs3/Emu/PBD/core/session/pbd_session_mode.h"

# Stand-ins for the environment snapshot. The probe takes the battle clock from its argument; "unset" means absent.
ENVIRONMENT = r'''#include <string>
#include <string_view>
namespace pbd::env {
    const char* clock_value;
    const wchar_t* clock_wide() {
        static std::wstring text;
        if (!clock_value) return nullptr;
        text.assign(clock_value, clock_value + std::char_traits<char>::length(clock_value));
        return text.c_str();
    }
}
'''

HOSTS = {
    "posix": "#undef _WIN32\nnamespace pbd::configuration { struct environment {\n"
             "const char* find_native(std::string_view) const { return pbd::env::clock_value; } };\n"
             "const environment& current() { static const environment value; return value; } }\n",
    "windows": "#define _WIN32 1\nnamespace pbd::configuration { struct environment {\n"
               "const wchar_t* find_native(std::string_view) const { return pbd::env::clock_wide(); } };\n"
               "const environment& current() { static const environment value; return value; } }\n",
}

MAIN = r'''
int main(int, char** argv) {
    pbd::env::clock_value = std::string_view(argv[1]) == "unset" ? nullptr : argv[1];
    const bool first = gpu_timestamps_constant();
    // The first answer holds for the process: a later environment that would answer otherwise is not read.
    pbd::env::clock_value = first ? "0" : "1";
    if (gpu_timestamps_constant() != first) return 2;
    return first ? 1 : 0;
}
'''


def policy_function():
    text = SOURCE.read_text(encoding="utf-8")
    start = text.index("inline bool gpu_timestamps_constant() noexcept")
    end, depth = text.index("{", start) + 1, 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


class TimestampPolicy(unittest.TestCase):
    def test_explicit_battle_clock_suppresses_host_time_on_each_host(self):
        compiler = shutil.which("cl") or shutil.which("c++")
        if not compiler:
            self.skipTest("A C++17 compiler is required for the timestamp policy probe")
        function = policy_function()
        with tempfile.TemporaryDirectory() as folder:
            for host, branch in HOSTS.items():
                source = Path(folder) / (host + ".cpp")
                exe = source.with_suffix(".exe")
                source.write_text(ENVIRONMENT + branch + function + MAIN, encoding="utf-8")
                args = (["/nologo", "/std:c++17", "/EHsc", str(source), "/Fe:" + str(exe)]
                        if Path(compiler).stem.lower() == "cl" else ["-std=c++17", str(source), "-o", str(exe)])
                subprocess.run([compiler, *args], cwd=folder, check=True, capture_output=True)
                for clock in ("unset", "", "0", "1", "2", "00", "true"):
                    expected = clock not in ("unset", "", "0")
                    with self.subTest(host=host, clock=clock):
                        result = subprocess.run([str(exe), clock], check=False)
                        self.assertEqual(result.returncode, int(expected))


if __name__ == "__main__":
    unittest.main()
