"""Configuration, companion, and live negative/recovery tests for SDK LSP setup (D00 T01 s5)."""

from __future__ import annotations

import hashlib
import http.server
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "scripts"


def _load_lib(name: str):
    path = SCRIPTS / "lib" / f"{name}.py"
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


lsp_table = _load_lib("lsp_table")
lsp_client = _load_lib("lsp_client")


def kill_process_tree(pid: int) -> None:
    if os.name == "nt":
        subprocess.run(
            ["taskkill", "/F", "/T", "/PID", str(pid)],
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )


def run_cmd(
    argv: list[str],
    cwd: Path = ROOT,
    timeout: int = 60,
) -> subprocess.CompletedProcess[str]:
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = subprocess.Popen(
        argv,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        creationflags=creationflags,
    )
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        kill_process_tree(proc.pid)
        proc.wait(timeout=15)
        raise
    return subprocess.CompletedProcess(proc.args, proc.returncode, stdout, stderr)


class LspConfigTest(unittest.TestCase):
    def test_lsp_table_has_pinned_clangd_and_basedpyright(self) -> None:
        servers = {entry["name"]: entry for entry in lsp_table.load_servers(ROOT)}
        self.assertIn("clangd", servers)
        self.assertIn("basedpyright", servers)

        clangd = servers["clangd"]
        self.assertEqual(clangd["command"][0], "reskit/llvm-mingw/bin/clangd.exe")
        self.assertIn("--compile-commands-dir=build/debug", clangd["command"])
        self.assertIn("--query-driver=**/reskit/llvm-mingw/bin/*", clangd["command"])
        self.assertEqual(clangd["requires"], "build/debug/compile_commands.json")
        self.assertEqual(clangd["install"], "pwsh scripts/bootstrap.ps1")
        self.assertIn("build/debug/compile_commands.json", clangd["note"] or "")

        basedpyright = servers["basedpyright"]
        self.assertEqual(basedpyright["command"][0], "basedpyright-langserver")
        self.assertIn("--stdio", basedpyright["command"])

        clangd_bin = lsp_table.find_program(ROOT, clangd)
        self.assertIsNotNone(clangd_bin)
        expected_dir = (ROOT / "reskit" / "llvm-mingw" / "bin").resolve()
        self.assertEqual(Path(clangd_bin).resolve().parent, expected_dir)

        pyright_bin = lsp_table.find_program(ROOT, basedpyright)
        self.assertIsNotNone(
            pyright_bin,
            "basedpyright-langserver must resolve on PATH (install: python -m pip install basedpyright==1.40.2)",
        )

    def test_clangd_and_toolchain_cpp_compdb_aligned(self) -> None:
        clangd_cfg = (ROOT / ".clangd").read_text(encoding="utf-8")
        self.assertRegex(clangd_cfg, r"(?m)^\s*CompilationDatabase:\s*build/debug\s*$")

        pins = json.loads((ROOT / ".conclave" / "toolchain-cpp.json").read_text(encoding="utf-8"))
        self.assertGreaterEqual(len(pins.get("search", [])), 1)
        self.assertEqual(pins["search"][0], "reskit/llvm-mingw/bin")
        self.assertEqual(pins["compdb"]["path"], "build/debug/compile_commands.json")

        clangd_tool = next(t for t in pins["tools"] if t["name"] == "clangd")
        self.assertEqual(clangd_tool["install"], "pwsh scripts/bootstrap.ps1")

        res = run_cmd([sys.executable, str(SCRIPTS / "toolchain-check.py"), "--pins", ".conclave/toolchain-cpp.json", "--json"])
        self.assertEqual(res.returncode, 0, f"toolchain-check failed:\n{res.stdout}\n{res.stderr}")
        payload = json.loads(res.stdout)
        clangd_info = next(t for t in payload["tools"] if t["name"] == "clangd")
        self.assertEqual(clangd_info["status"], "ok")
        expected_dir = (ROOT / "reskit" / "llvm-mingw" / "bin").resolve()
        self.assertEqual(Path(clangd_info["command"]).resolve().parent, expected_dir)

        compdb = ROOT / "build" / "debug" / "compile_commands.json"
        if compdb.is_file():
            compdb_res = run_cmd(
                [sys.executable, str(SCRIPTS / "compdb-check.py"), "--source", "shared/resolute-ui/src/theme.cpp"]
            )
            self.assertEqual(compdb_res.returncode, 0, f"compdb-check failed:\n{compdb_res.stdout}\n{compdb_res.stderr}")

    def test_toolchain_json_tracks_clangd_companion_and_replace_recovers_partial_install(self) -> None:
        manifest = json.loads((ROOT / "toolchain.json").read_text(encoding="utf-8"))
        llvm = next(c for c in manifest["components"] if c["name"] == "llvm-mingw")
        self.assertIn("bin/clangd.exe", llvm.get("companions", []))

        with tempfile.TemporaryDirectory(prefix="resolute-lsp-partial-") as tmp:
            fake_root = Path(tmp).resolve()
            (fake_root / "scripts").mkdir()
            shutil.copy2(SCRIPTS / "bootstrap.ps1", fake_root / "scripts" / "bootstrap.ps1")

            # Build a tiny local archive carrying the probe and every companion including bin/clangd.exe.
            archive = fake_root / "llvm-mingw-fixture.zip"
            with zipfile.ZipFile(archive, "w") as zf:
                zf.writestr("llvm-mingw/bin/clang.cmd", "@echo clang version 23.1.1\r\n")
                for rel in llvm["companions"]:
                    zf.writestr(f"llvm-mingw/{rel}", "fixture")
            # Serve the tiny local archive over loopback HTTP so bootstrap -Replace runs its full
            # download, SHA-256 verification, extraction, and atomic swap path without network access.
            archive_bytes = archive.read_bytes()
            sha256 = hashlib.sha256(archive_bytes).hexdigest()

            class _Handler(http.server.BaseHTTPRequestHandler):
                def do_GET(self) -> None:
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(archive_bytes)))
                    self.end_headers()
                    self.wfile.write(archive_bytes)

                def log_message(self, format: str, *args: object) -> None:
                    return

            server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
            port = server.server_address[1]
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                fake_llvm = dict(llvm)
                fake_llvm["probe"] = "bin/clang.cmd"
                fake_llvm["url"] = f"http://127.0.0.1:{port}/llvm-mingw-fixture.zip"
                fake_llvm["sha256"] = sha256
                fake_llvm["bytes"] = len(archive_bytes)
                single_manifest = {"pinned": manifest["pinned"], "components": [fake_llvm]}
                (fake_root / "toolchain.json").write_text(json.dumps(single_manifest, indent=2), encoding="utf-8")

                llvm_dir = fake_root / "reskit" / fake_llvm["dir"]
                bin_dir = llvm_dir / "bin"
                bin_dir.mkdir(parents=True)
                (llvm_dir / ".pinned-version").write_text(fake_llvm["version"] + "\n", encoding="utf-8")
                (bin_dir / "clang.cmd").write_text("@echo clang version 23.1.1\r\n", encoding="utf-8")
                # Populate all companions except bin/clangd.exe to simulate a partial install.
                for rel in fake_llvm["companions"]:
                    if rel != "bin/clangd.exe":
                        (llvm_dir / rel).write_bytes(b"fixture")

                partial = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1"], cwd=fake_root)
                self.assertNotEqual(partial.returncode, 0, "bootstrap must fail when bin/clangd.exe is missing")
                combined = partial.stdout + partial.stderr
                self.assertIn("bin/clangd.exe", combined)
                self.assertIn("-Replace", combined)

                # Re-running with -Replace restores the missing companion and makes the install complete.
                replaced = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1", "-Replace"], cwd=fake_root)
                self.assertEqual(replaced.returncode, 0, f"-Replace failed:\n{replaced.stdout}\n{replaced.stderr}")
                self.assertTrue((llvm_dir / "bin" / "clangd.exe").is_file())

                complete = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1"], cwd=fake_root)
                self.assertEqual(complete.returncode, 0, f"complete install should skip:\n{complete.stdout}\n{complete.stderr}")
                self.assertIn("[SKIP]", complete.stdout)
            finally:
                server.shutdown()
                server.server_close()
                thread.join(timeout=5)

    def test_normalize_uri_matches_windows_vscode_uri_format(self) -> None:
        if os.name != "nt":
            self.skipTest("Windows drive-letter URI normalization test")
        sample = Path("D:/GitHub/Resolute-SDK/scripts/todo-graph.py")
        vscode_style = "file:///d%3A/GitHub/Resolute-SDK/scripts/todo-graph.py"
        self.assertEqual(lsp_client.normalize_uri(vscode_style), sample.resolve().as_uri())

    def test_scratch_cpp_negative_and_recovery_with_pinned_clangd(self) -> None:
        servers = {entry["name"]: entry for entry in lsp_table.load_servers(ROOT)}
        clangd_exe = (ROOT / "reskit" / "llvm-mingw" / "bin" / "clangd.exe").resolve()
        clangxx_exe = (ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe").resolve()
        self.assertTrue(clangd_exe.is_file(), f"missing {clangd_exe}")

        ver = run_cmd([str(clangd_exe), "--version"])
        self.assertEqual(ver.returncode, 0)
        m = re.search(r"clangd version ([0-9]+(?:\.[0-9]+)*)", ver.stdout)
        self.assertIsNotNone(m, f"could not parse clangd version from: {ver.stdout}")
        expected_version = m.group(1)

        with tempfile.TemporaryDirectory(prefix="resolute-clangd-probe-") as tmp:
            proj = Path(tmp).resolve()
            (proj / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: build/debug\n", encoding="utf-8")
            build_dir = proj / "build" / "debug"
            build_dir.mkdir(parents=True)
            src = proj / "probe.cpp"
            compdb = [
                {
                    "directory": build_dir.as_posix(),
                    "command": f'"{clangxx_exe.as_posix()}" -std=c++23 -c "{src.as_posix()}" -o probe.obj',
                    "file": src.as_posix(),
                }
            ]
            (build_dir / "compile_commands.json").write_text(json.dumps(compdb, indent=2), encoding="utf-8")

            entry = dict(servers["clangd"])
            entry["command"] = [str(clangd_exe), *servers["clangd"]["command"][1:]]
            entry["settle"] = 1

            # Negative case: deliberate syntax error on line 3.
            src.write_text("#include <vector>\n\nint broken( { return 0; }\n", encoding="utf-8")
            bad = lsp_client.run_server(entry, proj, [src], timeout=60)
            self.assertEqual(bad["status"], "ok", f"clangd bad run failed: {bad}")
            self.assertEqual(bad["files"], 1)
            self.assertEqual(bad["unanswered"], [])
            self.assertIn(f"clangd version {expected_version}", bad["stderr"])
            self.assertIn("build/debug/compile_commands.json", bad["stderr"].replace("\\", "/"))
            errors = [r for r in bad["rows"] if r["severity"] == "error" and r["file"] == "probe.cpp"]
            self.assertTrue(
                any(r["line"] == 3 for r in errors),
                f"expected clangd error at probe.cpp:3, got: {bad['rows']}",
            )

            # Recovery case: restore valid C++.
            src.write_text("#include <vector>\n\nint ok() { std::vector<int> v{1, 2}; return static_cast<int>(v.size()); }\n", encoding="utf-8")
            good = lsp_client.run_server(entry, proj, [src], timeout=60)
            self.assertEqual(good["status"], "ok", f"clangd good run failed: {good}")
            self.assertEqual(good["files"], 1)
            self.assertEqual(good["unanswered"], [])
            good_errors = [r for r in good["rows"] if r["severity"] == "error"]
            self.assertEqual(good_errors, [], f"expected zero errors after restore, got: {good_errors}")

    def test_scratch_python_negative_and_recovery_with_basedpyright(self) -> None:
        servers = {entry["name"]: entry for entry in lsp_table.load_servers(ROOT)}
        entry = dict(servers["basedpyright"])
        entry["settle"] = 1

        with tempfile.TemporaryDirectory(prefix="resolute-pyright-probe-") as tmp:
            proj = Path(tmp).resolve()
            src = proj / "probe.py"

            # Negative case: deliberate syntax error on line 2.
            src.write_text("value = 1\ndef broken(:\n    return value\n", encoding="utf-8")
            bad = lsp_client.run_server(entry, proj, [src], timeout=60)
            self.assertEqual(bad["status"], "ok", f"basedpyright bad run failed: {bad}")
            self.assertEqual(bad["files"], 1)
            self.assertEqual(bad["unanswered"], [])
            errors = [r for r in bad["rows"] if r["severity"] == "error" and r["file"] == "probe.py"]
            self.assertTrue(
                any(r["line"] == 2 for r in errors),
                f"expected basedpyright error at probe.py:2, got: {bad['rows']}",
            )

            # Recovery case: restore valid Python.
            src.write_text("value = 1\ndef ok() -> int:\n    return value\n", encoding="utf-8")
            good = lsp_client.run_server(entry, proj, [src], timeout=60)
            self.assertEqual(good["status"], "ok", f"basedpyright good run failed: {good}")
            self.assertEqual(good["files"], 1)
            self.assertEqual(good["unanswered"], [])
            good_errors = [r for r in good["rows"] if r["severity"] == "error"]
            self.assertEqual(good_errors, [], f"expected zero errors after restore, got: {good_errors}")


if __name__ == "__main__":
    unittest.main()
