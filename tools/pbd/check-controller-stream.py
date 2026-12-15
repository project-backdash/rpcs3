"""Check that the real Linux controller helper answers and closes on SIGTERM."""
import argparse
import json
import os
from pathlib import Path
import select
import signal
import subprocess
import tempfile
import time


def check(executable: Path, workspace: Path):
    directory = Path(tempfile.mkdtemp(prefix="controller-stream-", dir=workspace))
    config = directory / "settings.json"
    config.write_text("{}\n", encoding="utf-8")
    env = os.environ.copy()
    env.pop("SDL_NO_SIGNAL_HANDLERS", None)
    for key, name in (("HOME", "home"), ("XDG_CONFIG_HOME", "config"), ("XDG_CACHE_HOME", "cache"),
                      ("XDG_DATA_HOME", "data"), ("XDG_RUNTIME_DIR", "runtime")):
        private = directory / name
        private.mkdir(mode=0o700)
        env[key] = str(private)
    env["RPCS3_CONFIG_DIR"] = str(directory / "rpcs3")
    with (directory / "stderr.log").open("wb") as stderr:
        child = subprocess.Popen([str(executable), "--pbd-controller-stream", str(config), str(os.getpid())],
                                 env=env, stdout=subprocess.PIPE, stderr=stderr, bufsize=0)
        retained = os.pidfd_open(child.pid)
        try:
            deadline = time.monotonic() + 5
            answer = None
            with (directory / "stdout.log").open("wb") as output:
                while time.monotonic() < deadline:
                    if not select.select([child.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
                        break
                    line = child.stdout.readline()
                    if not line:
                        break
                    output.write(line)
                    answer = json.loads(line)
                    break
            if answer is None:
                raise AssertionError("The controller helper did not answer")
            if answer.get("version") != 1 or not isinstance(answer.get("pads"), list):
                raise AssertionError("The controller helper returned an invalid sample")
            signal.pidfd_send_signal(retained, signal.SIGTERM)
            code = child.wait(timeout=5)
            if code != 0:
                raise AssertionError(f"The controller helper did not close cleanly: {code}")
            print(json.dumps({"controller_stream": "passed", "exit_code": code, "evidence": str(directory)}))
        finally:
            if child.poll() is None:
                signal.pidfd_send_signal(retained, signal.SIGKILL)
                child.wait(timeout=5)
            os.close(retained)
            child.stdout.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True, type=Path)
    parser.add_argument("--workspace", required=True, type=Path)
    args = parser.parse_args()
    check(args.executable.resolve(strict=True), args.workspace.resolve(strict=True))
