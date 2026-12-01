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
    env: dict[str, str] | None = None,
    timeout: int = 60,
) -> subprocess.CompletedProcess[str]:
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    proc = subprocess.Popen(
        argv,
        cwd=cwd,
        env=full_env,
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
        self.assertEqual(basedpyright["install"], "python -m pip install basedpyright==1.40.2")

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
        self.assertTrue(pins.get("search_only"))
        self.assertEqual(pins["compdb"]["path"], "build/debug/compile_commands.json")
        build_files = set(pins["compdb"]["build_files"])
        for required_cmake in (
            "CMakeLists.txt",
            "CMakePresets.json",
            "cmake/ResoluteSdk.cmake",
            "shared/resolute-ui/CMakeLists.txt",
            "shared/lucide/CMakeLists.txt",
            "tests/CMakeLists.txt",
        ):
            self.assertIn(required_cmake, build_files)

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

    def test_toolchain_check_refuses_system_path_clangd_when_reskit_missing(self) -> None:
        with tempfile.TemporaryDirectory(prefix="resolute-tc-search-only-") as tmp:
            fake_root = Path(tmp).resolve()
            fake_path_dir = fake_root / "fake-system-bin"
            fake_path_dir.mkdir()
            (fake_path_dir / "clangd.cmd").write_text("@echo clangd version 23.1.1\r\n", encoding="utf-8")
            res = run_cmd(
                [
                    sys.executable,
                    str(SCRIPTS / "toolchain-check.py"),
                    "--pins",
                    str(ROOT / ".conclave" / "toolchain-cpp.json"),
                    "--root",
                    str(fake_root),
                    "--json",
                ],
                env={"PATH": str(fake_path_dir) + os.pathsep + os.environ.get("PATH", "")},
            )
            self.assertEqual(res.returncode, 3, f"expected exit 3 when reskit is absent:\n{res.stdout}\n{res.stderr}")
            payload = json.loads(res.stdout)
            clangd_info = next(t for t in payload["tools"] if t["name"] == "clangd")
            self.assertEqual(clangd_info["status"], "setup_required")
            self.assertIn("pwsh scripts/bootstrap.ps1", clangd_info["detail"])

    def test_toolchain_json_tracks_clangd_companion_and_replace_recovers_partial_install(self) -> None:
        manifest = json.loads((ROOT / "toolchain.json").read_text(encoding="utf-8"))
        llvm = next(c for c in manifest["components"] if c["name"] == "llvm-mingw")
        self.assertIn("bin/clangd.exe", llvm.get("companions", []))

        with tempfile.TemporaryDirectory(prefix="resolute-lsp-partial-") as tmp:
            fake_root = Path(tmp).resolve()
            private_tmp = fake_root / "private-tmp"
            private_tmp.mkdir()
            child_env = {"TEMP": str(private_tmp), "TMP": str(private_tmp)}

            (fake_root / "scripts").mkdir()
            shutil.copy2(SCRIPTS / "bootstrap.ps1", fake_root / "scripts" / "bootstrap.ps1")
            shutil.copy2(SCRIPTS / "cpp-env.ps1", fake_root / "scripts" / "cpp-env.ps1")

            archive = fake_root / "llvm-mingw-fixture.zip"
            with zipfile.ZipFile(archive, "w") as zf:
                zf.writestr("llvm-mingw/bin/clang.cmd", "@echo clang version 23.1.1\r\n")
                for rel in llvm["companions"]:
                    zf.writestr(f"llvm-mingw/{rel}", "fixture")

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

                partial = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1"], cwd=fake_root, env=child_env)
                self.assertNotEqual(partial.returncode, 0, "bootstrap must fail when bin/clangd.exe is missing")
                combined = partial.stdout + partial.stderr
                self.assertIn("bin/clangd.exe", combined)
                self.assertIn("-Replace", combined)

                cpp_env_partial = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/cpp-env.ps1"], cwd=fake_root, env=child_env)
                self.assertNotEqual(cpp_env_partial.returncode, 0, "cpp-env must fail when bin/clangd.exe is missing")
                self.assertIn("bin/clangd.exe", cpp_env_partial.stdout + cpp_env_partial.stderr)

                # Re-running with -Replace restores the missing companion and makes both checks pass.
                replaced = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1", "-Replace"], cwd=fake_root, env=child_env)
                self.assertEqual(replaced.returncode, 0, f"-Replace failed:\n{replaced.stdout}\n{replaced.stderr}")
                self.assertTrue((llvm_dir / "bin" / "clangd.exe").is_file())

                complete = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/bootstrap.ps1"], cwd=fake_root, env=child_env)
                self.assertEqual(complete.returncode, 0, f"complete install should skip:\n{complete.stdout}\n{complete.stderr}")
                self.assertIn("[SKIP]", complete.stdout)

                cpp_env_ok = run_cmd(["pwsh", "-NoProfile", "-File", "scripts/cpp-env.ps1"], cwd=fake_root, env=child_env)
                self.assertEqual(cpp_env_ok.returncode, 0, f"cpp-env should pass after -Replace:\n{cpp_env_ok.stdout}\n{cpp_env_ok.stderr}")
            finally:
                server.shutdown()
                server.server_close()
                thread.join(timeout=5)

    def test_normalize_uri_lexical_windows_and_malformed_safety(self) -> None:
        if os.name != "nt":
            self.skipTest("Windows drive-letter URI normalization test")
        sample = (ROOT / "scripts" / "todo-graph.py").resolve()
        sample_uri = sample.as_uri()
        drive = sample.drive[0].lower()
        rest = sample_uri.split(":", 2)[2]
        vscode_style = f"file:///{drive}%3A{rest}"
        self.assertEqual(lsp_client.normalize_uri(vscode_style), sample_uri)

        # Drive-letter canonicalization must not depend on the drive volume existing.
        self.assertEqual(
            lsp_client.normalize_uri("file:///z%3A/example/probe.py"),
            "file:///Z:/example/probe.py",
        )
        # Malformed authority must never raise and terminate the reader thread.
        self.assertEqual(lsp_client.normalize_uri("file://[bad/probe.py"), "file://[bad/probe.py")
        # UNC paths must normalize lexically without filesystem/network access.
        self.assertEqual(
            lsp_client.normalize_uri("file://nonexistent.invalid/share/probe.py"),
            "file://nonexistent.invalid/share/probe.py",
        )

    def test_scratch_cli_negative_and_recovery_for_clangd_and_basedpyright(self) -> None:
        clangd_exe = (ROOT / "reskit" / "llvm-mingw" / "bin" / "clangd.exe").resolve()
        clangxx_exe = (ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe").resolve()
        self.assertTrue(clangd_exe.is_file(), f"missing {clangd_exe}")

        ver = run_cmd([str(clangd_exe), "--version"])
        self.assertEqual(ver.returncode, 0)
        m = re.search(r"clangd version ([0-9]+(?:\.[0-9]+)*)", ver.stdout)
        self.assertIsNotNone(m, f"could not parse clangd version from: {ver.stdout}")
        expected_version = m.group(1)

        with tempfile.TemporaryDirectory(prefix="resolute-lsp-cli-probe-") as tmp:
            proj = Path(tmp).resolve()
            (proj / ".conclave").mkdir()
            shutil.copy2(ROOT / ".conclave" / "lsp.json", proj / ".conclave" / "lsp.json")
            (proj / ".clangd").write_text("CompileFlags:\n  CompilationDatabase: build/debug\n", encoding="utf-8")

            # Link the SDK's pinned llvm-mingw into proj/reskit/llvm-mingw so the verbatim .conclave/lsp.json
            # resolves reskit/llvm-mingw/bin/clangd.exe inside the scratch checkout.
            (proj / "reskit").mkdir()
            junction = proj / "reskit" / "llvm-mingw"
            mk = run_cmd(["cmd", "/c", "mklink", "/J", str(junction), str((ROOT / "reskit" / "llvm-mingw").resolve())])
            self.assertEqual(mk.returncode, 0, f"mklink /J failed: {mk.stdout}\n{mk.stderr}")
            try:
                build_dir = proj / "build" / "debug"
                build_dir.mkdir(parents=True)
                cpp_src = proj / "probe.cpp"
                py_src = proj / "probe.py"
                compdb = [
                    {
                        "directory": build_dir.as_posix(),
                        "command": f'"{clangxx_exe.as_posix()}" -std=c++23 -c "{cpp_src.as_posix()}" -o probe.obj',
                        "file": cpp_src.as_posix(),
                    }
                ]
                (build_dir / "compile_commands.json").write_text(json.dumps(compdb, indent=2), encoding="utf-8")

                # Negative case: deliberate syntax errors in both C++ (line 3) and Python (line 2) via real CLI.
                cpp_src.write_text("#include <vector>\n\nint broken( { return 0; }\n", encoding="utf-8")
                py_src.write_text("value = 1\ndef broken(:\n    return value\n", encoding="utf-8")

                bad_cli = run_cmd(
                    [
                        sys.executable,
                        str(SCRIPTS / "lsp-diagnostics.py"),
                        "--root",
                        str(proj),
                        "--all",
                        "--settle",
                        "1",
                        "--json",
                        "probe.cpp",
                        "probe.py",
                    ],
                    timeout=90,
                )
                self.assertEqual(bad_cli.returncode, 1, f"expected exit 1 on errors:\n{bad_cli.stdout}\n{bad_cli.stderr}")
                bad = json.loads(bad_cli.stdout)
                for srv in ("clangd", "basedpyright"):
                    self.assertEqual(bad["servers"][srv]["status"], "ok", f"{srv} not ok: {bad['servers']}")
                    self.assertEqual(bad["servers"][srv]["files"], 1)
                    self.assertEqual(bad["servers"][srv]["unanswered"], [])
                cpp_errs = [d for d in bad["diagnostics"] if d["server"] == "clangd" and d["severity"] == "error" and d["file"] == "probe.cpp"]
                py_errs = [d for d in bad["diagnostics"] if d["server"] == "basedpyright" and d["severity"] == "error" and d["file"] == "probe.py"]
                self.assertTrue(any(d["line"] == 3 for d in cpp_errs), f"expected clangd error at probe.cpp:3, got: {cpp_errs}")
                self.assertTrue(any(d["line"] == 2 for d in py_errs), f"expected basedpyright error at probe.py:2, got: {py_errs}")

                # Recovery case: restore both files and verify exit 0 + verbose clangd version & compdb.
                cpp_src.write_text("#include <vector>\n\nint ok() { std::vector<int> v{1, 2}; return static_cast<int>(v.size()); }\n", encoding="utf-8")
                py_src.write_text("value = 1\ndef ok() -> int:\n    return value\n", encoding="utf-8")

                good_cli = run_cmd(
                    [
                        sys.executable,
                        str(SCRIPTS / "lsp-diagnostics.py"),
                        "--root",
                        str(proj),
                        "--all",
                        "--settle",
                        "1",
                        "--json",
                        "probe.cpp",
                        "probe.py",
                    ],
                    timeout=90,
                )
                self.assertEqual(good_cli.returncode, 0, f"expected exit 0 after restore:\n{good_cli.stdout}\n{good_cli.stderr}")
                good = json.loads(good_cli.stdout)
                for srv in ("clangd", "basedpyright"):
                    self.assertEqual(good["servers"][srv]["status"], "ok")
                    self.assertEqual(good["servers"][srv]["files"], 1)
                    self.assertEqual(good["servers"][srv]["unanswered"], [])
                self.assertEqual(good["failing"], 0)

                verbose_cli = run_cmd(
                    [
                        sys.executable,
                        str(SCRIPTS / "lsp-diagnostics.py"),
                        "--root",
                        str(proj),
                        "--server",
                        "clangd",
                        "--settle",
                        "1",
                        "--verbose",
                        "probe.cpp",
                    ],
                    timeout=90,
                )
                self.assertEqual(verbose_cli.returncode, 0, f"verbose clangd failed:\n{verbose_cli.stdout}\n{verbose_cli.stderr}")
                combined_verbose = (verbose_cli.stdout + verbose_cli.stderr).replace("\\", "/")
                self.assertIn(f"clangd version {expected_version}", combined_verbose)
                self.assertIn("build/debug/compile_commands.json", combined_verbose)

                # --require-all must fail nonzero (exit 3) when either configured server is unavailable.
                missing_cfg = json.loads((proj / ".conclave" / "lsp.json").read_text(encoding="utf-8"))
                for entry in missing_cfg["servers"]:
                    if entry["name"] == "basedpyright":
                        entry["command"] = ["no-such-basedpyright-server", "--stdio"]
                (proj / ".conclave" / "lsp.json").write_text(json.dumps(missing_cfg, indent=2), encoding="utf-8")
                missing_cli = run_cmd(
                    [
                        sys.executable,
                        str(SCRIPTS / "lsp-diagnostics.py"),
                        "--root",
                        str(proj),
                        "--all",
                        "--require-all",
                        "--settle",
                        "1",
                        "--json",
                        "probe.cpp",
                        "probe.py",
                    ],
                    timeout=90,
                )
                self.assertEqual(missing_cli.returncode, 3, f"--require-all must exit 3 when basedpyright is missing:\n{missing_cli.stdout}\n{missing_cli.stderr}")
                missing_doc = json.loads(missing_cli.stdout)
                self.assertEqual(missing_doc["servers"]["clangd"]["status"], "ok")
                self.assertEqual(missing_doc["servers"]["basedpyright"]["status"], "missing")
            finally:
                if junction.exists():
                    os.rmdir(junction)

    def test_sdk_named_files_checkpoint_and_verbose_compdb(self) -> None:
        compdb = ROOT / "build" / "debug" / "compile_commands.json"
        if not compdb.is_file():
            self.skipTest("build/debug/compile_commands.json not present")
        clangd_exe = (ROOT / "reskit" / "llvm-mingw" / "bin" / "clangd.exe").resolve()
        ver = run_cmd([str(clangd_exe), "--version"])
        self.assertEqual(ver.returncode, 0)
        m = re.search(r"clangd version ([0-9]+(?:\.[0-9]+)*)", ver.stdout)
        self.assertIsNotNone(m)
        expected_version = m.group(1)

        both = run_cmd(
            [
                sys.executable,
                str(SCRIPTS / "lsp-diagnostics.py"),
                "--all",
                "--require-all",
                "--settle",
                "1",
                "--json",
                "shared/resolute-ui/src/theme.cpp",
                "scripts/todo-graph.py",
            ],
            timeout=120,
        )
        self.assertEqual(both.returncode, 0, f"SDK combined checkpoint failed:\n{both.stdout}\n{both.stderr}")
        doc = json.loads(both.stdout)
        for srv in ("clangd", "basedpyright"):
            self.assertEqual(doc["servers"][srv]["status"], "ok", f"{srv} not ok: {doc['servers']}")
            self.assertEqual(doc["servers"][srv]["files"], 1)
            self.assertEqual(doc["servers"][srv]["unanswered"], [])
        self.assertEqual(doc["failing"], 0)

        verbose = run_cmd(
            [
                sys.executable,
                str(SCRIPTS / "lsp-diagnostics.py"),
                "--server",
                "clangd",
                "--settle",
                "1",
                "--verbose",
                "shared/resolute-ui/src/theme.cpp",
            ],
            timeout=120,
        )
        self.assertEqual(verbose.returncode, 0, f"SDK verbose clangd failed:\n{verbose.stdout}\n{verbose.stderr}")
        combined = (verbose.stdout + verbose.stderr).replace("\\", "/")
        self.assertIn(f"clangd version {expected_version}", combined)
        self.assertIn("build/debug/compile_commands.json", combined)
        self.assertIn("shared/resolute-ui/src/theme.cpp", combined)


if __name__ == "__main__":
    unittest.main()
