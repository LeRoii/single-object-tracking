"""Exercise the deployed shell script without touching a live application."""
import pathlib
import shutil
import signal
import subprocess
import tempfile
import unittest

SOURCE = pathlib.Path(__file__).resolve().parents[1] / "adapters/a8/stop-test.sh"


class StopTest(unittest.TestCase):
    def test_scoped_shutdown(self):
        with tempfile.TemporaryDirectory(prefix="a8 stop ") as directory:
            root = pathlib.Path(directory)
            script = root / "stop-test.sh"
            shutil.copy(SOURCE, script)
            shells = [["sh"]]
            if shutil.which("busybox"):
                shells.append(["busybox", "sh"])
            for shell in shells:
                with self.subTest(shell=shell):
                    self.check_stop(root, shell + [str(script)])

    def check_stop(self, root, command):
        def launch(folder, ignore_term):
            exe = folder / "bin/viewlink_app"
            exe.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(shutil.which("sleep"), exe)
            if ignore_term:
                return subprocess.Popen(["sh", "-c", 'trap "" TERM; exec "$1" 60',
                                         "sh", str(exe)])
            return subprocess.Popen([str(exe), "60"])

        def stop():
            return subprocess.check_output(command, text=True, timeout=12, cwd="/")

        other = launch(root / "other", False)
        try:
            for ignore in (False, True):
                target = launch(root, ignore)
                try:
                    if ignore:
                        # Wait until exec has replaced the transient shell.
                        import time
                        for _ in range(200):
                            if pathlib.Path(f"/proc/{target.pid}/exe").resolve() == root / "bin/viewlink_app":
                                break
                            time.sleep(0.01)
                    output = stop()
                    self.assertIn("Sent TERM", output)
                    self.assertEqual("Sent KILL" in output, ignore)
                    self.assertEqual(target.wait(timeout=1),
                                     -signal.SIGKILL if ignore else -signal.SIGTERM)
                    self.assertIsNone(other.poll())
                finally:
                    if target.poll() is None:
                        target.kill()
                    target.wait()
            self.assertIn("Already stopped", stop())
        finally:
            other.kill()
            other.wait()


if __name__ == "__main__":
    unittest.main()
