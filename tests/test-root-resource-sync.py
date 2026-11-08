"""Offline synchronization regressions; never contact GitHub/netdisks or devices."""
import copy
import datetime as dt
import http.server
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import socketserver
import struct
import sys
import tempfile
import threading
import unittest
from unittest import mock
import urllib.error
import zipfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("root_resource_sync", ROOT / "scripts/root-resource-sync/sync.py")
sync = importlib.util.module_from_spec(SPEC); SPEC.loader.exec_module(sync)
if not os.environ.get("ROOT_SYNC_TEST_TEMP"):
    raise RuntimeError("Set ROOT_SYNC_TEST_TEMP to this task's dedicated project TEMP directory")
TEST_ROOT = Path(os.environ["ROOT_SYNC_TEST_TEMP"]).resolve()
if not TEST_ROOT.is_relative_to((ROOT / "TEMP").resolve()):
    raise RuntimeError("Test output must remain in project TEMP")
TEST_ROOT.mkdir(parents=True, exist_ok=True)


def zipped(files):
    result = io.BytesIO()
    with zipfile.ZipFile(result, "w") as archive:
        for name, content in files.items():
            info = zipfile.ZipInfo("safe"); info.filename = name
            archive.writestr(info, content)
    return result.getvalue()


def elf(kmi=None):
    result = bytearray(64); result[:6] = b"\x7fELF\x02\x01"; result[18:20] = b"\xb7\x00"
    struct.pack_into("<H", result, 16, 1 if kmi else 2)
    if kmi:
        android, kernel = kmi.split("-")
        result.extend(f"vermagic={kernel}.123-{android}-test SMP preempt\0".encode())
    return bytes(result)


def apk(family="magisk", code="31000", changed=b""):
    files = {"AndroidManifest.xml": ('<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
             'package="test.manager" android:versionName="31.0" android:versionCode="' + code + '"/>').encode(), "assets/content": changed}
    if family == "magisk":
        files.update({"assets/boot_patch.sh": b"overlay.d/sbin/magisk.xz overlay.d/sbin/init-ld.xz", "assets/stub.apk": b"stub", "lib/arm64-v8a/libmagisk.so": elf(),
                      "lib/arm64-v8a/libmagiskinit.so": elf(), "lib/arm64-v8a/libinit-ld.so": elf()})
    if family == "apatch": files["assets/kpimg"] = b"KP1158\0\0\0\x09\x0d\0" + bytes(64)
    return zipped(files)


class MockServer:
    def __init__(self):
        self.routes = {}; self.requests = []
        owner = self
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self): self.respond()
            def do_POST(self): self.respond()
            def do_PUT(self): self.respond()
            def respond(self):
                data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                owner.requests.append((self.command, self.path, dict(self.headers), data))
                result = owner.routes.get((self.command, self.path), (404, b"missing", {}))
                if callable(result): result = result(data)
                code, content, headers = result
                if not isinstance(content, bytes): content = sync.canonical(content)
                self.send_response(code)
                for key, value in headers.items(): self.send_header(key, value)
                if "Content-Length" not in headers: self.send_header("Content-Length", str(len(content)))
                self.end_headers()
                try: self.wfile.write(content)
                except (BrokenPipeError, ConnectionResetError): pass
            def log_message(self, *_): pass
        self.server = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"
    def __enter__(self): self.thread.start(); return self
    def __exit__(self, *_): self.server.shutdown(); self.server.server_close(); self.thread.join()


class SyncTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="case-", dir=TEST_ROOT); self.work = Path(self.temp.name)
        self.config = {"cloudRoot": sync.CLOUD_ROOT, "stateDirectory": str(self.work / "private"),
                       "catalogDirectory": str(self.work / "public"), "keyId": "offline-test", "expireDays": 7,
                       "openlistLocalUrl": "http://127.0.0.1:5244", "openlistUrl": "http://public.example:5244",
                       "catalogUrl": "http://public.example:5244/d/root-resources/catalog-v1.json",
                       "openlistUserBasePath": sync.CLOUD_ROOT}
    def tearDown(self): self.temp.cleanup()

    def signing(self):
        executable = shutil.which("openssl")
        if not executable:
            candidate = Path("C:/Program Files/Git/usr/bin/openssl.exe")
            if candidate.is_file(): executable = str(candidate)
        if not executable: self.skipTest("OpenSSL is required for RSA interop regression")
        original = sync.run
        def run(args, **kw):
            return original([executable if args[0] == "openssl" else args[0], *args[1:]], **kw)
        patch = mock.patch.object(sync, "run", side_effect=run); patch.start(); self.addCleanup(patch.stop)
        sync.initialize(self.config)

    def make_set(self, family="magisk", index=1, kmi="android13-5.15"):
        detector = sync.Detector(self.config, self.config["stateDirectory"], mock.Mock()); sid = f"{family}-stable-r{index}"
        files = {"manager": detector.asset(family, sid, "manager.apk", apk(family, changed=str(index).encode())),
                 "magiskboot": detector.asset(family, sid, "magiskboot.zip", b"pinned-test-tool")}
        modules = {}
        if family in ("kernelsu", "sukisu"):
            files["ksud"] = detector.asset(family, sid, "ksud.exe", b"pinned-test-ksud")
            files["init"] = detector.asset(family, sid, "ksuinit", elf())
            modules[kmi] = detector.asset(family, sid, "kernelsu.ko", elf(kmi))
        if family == "apatch": files["kptools"] = detector.asset(family, sid, "kptools.7z", b"tool")
        result = {"id": sid, "family": family, "version": "31.0", "versionCode": str(31000 + index), "channel": "stable",
                  "publishedAt": sync.iso(sync.now() - dt.timedelta(days=10-index)), "source": {"repo": sync.REPOS[family]},
                  "files": files, "modules": modules}
        if family == "apatch": result["kpVersion"] = "d09"
        return result

    def run_sync(self, candidate=None, fail=None):
        with mock.patch.dict(sync.REPOS, {"magisk": "topjohnwu/Magisk"}, clear=True), \
             mock.patch.object(sync.Detector, "release_candidates", return_value=[("stable", {})]), \
             mock.patch.object(sync.Detector, "discover_release", return_value=candidate, side_effect=fail), \
             mock.patch.object(sync, "OpenList") as cloud:
            return sync.sync_resources(self.config), cloud

    def payload(self):
        envelope = sync.read_json(Path(self.config["catalogDirectory"]) / "catalog-v1.json")
        return json.loads(sync.unb64(envelope["payload"]))

    def test_canonical_rsa_encoding_and_url_restrictions(self):
        self.assertEqual(sync.canonical({"z": 1, "a": "秋白"}), '{"a":"秋白","z":1}'.encode())
        self.assertEqual(sync.unb64(sync.b64(b"\0\xff")), b"\0\xff")
        for value in ("a=", "a+", "a/", "a\n"):
            with self.assertRaises((sync.SyncError, ValueError)): sync.unb64(value)
        self.assertTrue(sync.official_url(sync.PINNED_TOOLS["ksud"]["url"]))
        self.assertFalse(sync.official_url("https://evil.example/releases/download/v1/tool"))

    def test_zip_traversal_duplicates_and_symlinks(self):
        for name in ("../file", "/file", "C:/file", "a\\file", "aux.exe"):
            with zipfile.ZipFile(io.BytesIO(zipped({name: b"x"}))) as archive:
                with self.assertRaises(sync.SyncError): sync.safe_members(archive)
        with zipfile.ZipFile(io.BytesIO(zipped({"A/file": b"a", "a/FILE": b"b"}))) as archive:
            with self.assertRaises(sync.SyncError): sync.safe_members(archive)
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            info = zipfile.ZipInfo("link"); info.external_attr = 0o120777 << 16; archive.writestr(info, "target")
        with zipfile.ZipFile(io.BytesIO(data.getvalue())) as archive:
            with self.assertRaises(sync.SyncError): sync.safe_members(archive)

    def test_apk_and_kpimg_metadata(self):
        self.assertEqual(sync.apk_metadata(apk(), "magisk"), ("31.0", "31000"))
        self.assertEqual(sync.kpimg_version(apk("apatch")), "0.13.9")
        with self.assertRaises(sync.SyncError): sync.apk_metadata(apk("kernelsu"), "magisk")

    def test_apk_allows_case_sensitive_android_resource_names(self):
        data = io.BytesIO(apk())
        with zipfile.ZipFile(data, "a") as archive:
            archive.writestr("res/cn.xml", b"one"); archive.writestr("res/Cn.xml", b"two"); archive.writestr("res/con.xml", b"three")
        self.assertEqual(sync.apk_metadata(data.getvalue(), "magisk"), ("31.0", "31000"))

    def test_magisk_payload_format_is_checked(self):
        with zipfile.ZipFile(io.BytesIO(apk())) as archive: files = {n: archive.read(n) for n in archive.namelist()}
        files["assets/boot_patch.sh"] = b"new-incompatible-format"
        with self.assertRaises(sync.SyncError): sync.apk_metadata(zipped(files), "magisk")
        files["assets/boot_patch.sh"] = b"overlay.d/sbin/magisk.xz overlay.d/sbin/init-ld.xz"
        files["lib/arm64-v8a/libmagisk.so"] = b"invalid-elf"
        with self.assertRaises(sync.SyncError): sync.apk_metadata(zipped(files), "magisk")

    def test_manager_selection_excludes_variants(self):
        self.assertEqual(sync.choose_apk(["manager-universal.apk", "manager-arm64.apk", "manager-debug.apk"]), "manager-universal.apk")
        for names in (["a.apk", "b.apk"], ["manager-spoofed.apk"], ["manager-obfuscated.apk"]):
            with self.assertRaises(sync.SyncError): sync.choose_apk(names)

    def test_module_vermagic_and_elf_architecture(self):
        sync.validate_elf(elf("android13-5.15"), module_kmi="android13-5.15")
        official_style = elf("android14-6.1").replace(b"6.1.123-android14-test SMP preempt\0", b"6.1.166-dirty SMP preempt mod_unload modversions aarch64\0")
        sync.validate_elf(official_style, module_kmi="android14-6.1")
        for data, kmi in ((elf("android12-5.10"), "android13-5.15"), (elf(), "android13-5.15"), (b"bad", None)):
            with self.assertRaises(sync.SyncError): sync.validate_elf(data, module_kmi=kmi)

    def test_http_stream_limits_conditional_and_integrity(self):
        with MockServer() as server:
            server.routes[("GET", "/asset")] = (200, b"test-content", {"ETag": '"v1"'})
            target = self.work / "download"
            result = sync.Http().stream(server.url + "/asset", target)
            self.assertEqual(result["sha256"], sync.sha(b"test-content")); self.assertEqual(result["etag"], '"v1"')
            with self.assertRaises(sync.SyncError): sync.Http().stream(server.url + "/asset", target, limit=3)
            self.assertEqual(target.read_bytes(), b"test-content"); self.assertFalse(target.with_suffix(".part").exists())
            server.routes[("GET", "/asset")] = (304, b"", {})
            self.assertTrue(sync.Http().stream(server.url + "/asset", target, headers={"If-None-Match": '"v1"'})["notModified"])

    def test_http_retries_and_safe_errors(self):
        with MockServer() as server, mock.patch.object(sync.time, "sleep"):
            server.routes[("GET", "/secret-token")] = (503, b"password=never-print", {})
            with self.assertRaises(sync.SyncError) as error: sync.Http().request(server.url + "/secret-token")
            self.assertEqual(len(server.requests), 3)
            self.assertNotIn("secret-token", str(error.exception)); self.assertNotIn("password", str(error.exception))

    def test_http_github_token_stays_at_api_origin(self):
        http = sync.Http("read-token")
        self.assertIn("Authorization", http.headers("https://api.github.com/repos/x/y", {}))
        self.assertNotIn("Authorization", http.headers("https://github.com/x/y", {}))
        self.assertNotIn("Authorization", http.headers("https://cdn.example/asset", {}))

    def test_http_final_direct_link_cannot_return_to_server(self):
        response = mock.MagicMock(); response.__enter__.return_value = response
        response.geturl.return_value = "https://public.example/proxy"
        http = sync.Http(); http.opener.open = mock.Mock(return_value=response)
        with self.assertRaises(sync.SyncError): http.stream("https://cdn.example/file", self.work / "x", blocked_hosts={"public.example"})

    def test_cancelled_download_keeps_completed_cache(self):
        target = self.work / "download"; target.write_bytes(b"completed-cache")
        response = mock.MagicMock(); response.__enter__.return_value = response
        response.geturl.return_value = "https://cdn.example/file"; response.headers = {}
        response.read.side_effect = [b"partial", KeyboardInterrupt()]
        http = sync.Http(); http.opener.open = mock.Mock(return_value=response)
        with self.assertRaises(KeyboardInterrupt): http.stream("https://cdn.example/file", target)
        self.assertEqual(target.read_bytes(), b"completed-cache"); self.assertFalse((self.work / "download.part").exists())

    def test_invalid_gzip_is_a_recoverable_candidate_error(self):
        with self.assertRaises(sync.SyncError): sync.gunzip(b"invalid gzip")

    def test_same_tag_content_change_and_304_cache(self):
        detector = sync.Detector({}, self.work, mock.Mock()); url = sync.PINNED_TOOLS["ksud"]["url"]
        def stream(_url, target, **kw):
            Path(target).write_bytes(b"first"); return {"size": 5, "sha256": sync.sha(b"first"), "etag": '"first"'}
        detector.http.stream.side_effect = stream
        self.assertEqual(detector.download(url), b"first")
        other = sync.Detector({}, self.work, mock.Mock()); other.http.stream.return_value = {"notModified": True}
        self.assertEqual(other.download(url), b"first")
        self.assertEqual(other.http.stream.call_args.kwargs["headers"], {"If-None-Match": '"first"'})
        changed = sync.Detector({}, self.work, mock.Mock())
        def updated(_url, target, **kw):
            Path(target).write_bytes(b"second"); return {"size": 6, "sha256": sync.sha(b"second"), "etag": '"second"'}
        changed.http.stream.side_effect = updated
        self.assertEqual(changed.download(url), b"second")

    def test_corrupt_cached_download_refetched_without_conditional(self):
        detector = sync.Detector({}, self.work, mock.Mock()); url = sync.PINNED_TOOLS["ksud"]["url"]
        target = detector.upstream / sync.sha(url.encode()); target.write_bytes(b"corrupt")
        sync.write_json(target.with_suffix(".json"), {"sha256": sync.sha(b"good"), "etag": '"old"'})
        def stream(_url, target, **kw):
            Path(target).write_bytes(b"good"); return {"size": 4, "sha256": sync.sha(b"good")}
        detector.http.stream.side_effect = stream
        self.assertEqual(detector.download(url), b"good"); self.assertEqual(detector.http.stream.call_args.kwargs["headers"], {})

    def test_corrupt_cache_metadata_is_refetched(self):
        detector = sync.Detector({}, self.work, mock.Mock()); url = sync.PINNED_TOOLS["ksud"]["url"]
        target = detector.upstream / sync.sha(url.encode()); target.with_suffix(".json").write_text("broken json")
        def stream(_url, target, **kw):
            Path(target).write_bytes(b"good"); return {"size": 4, "sha256": sync.sha(b"good")}
        detector.http.stream.side_effect = stream
        self.assertEqual(detector.download(url), b"good"); self.assertEqual(detector.http.stream.call_args.kwargs["headers"], {})

    def test_pinned_tool_hash_is_enforced(self):
        detector = sync.Detector({}, self.work, mock.Mock())
        def stream(_url, target, **kw):
            Path(target).write_bytes(b"bad"); return {"size": 3, "sha256": sync.sha(b"bad")}
        detector.http.stream.side_effect = stream
        with self.assertRaises(sync.SyncError): detector.download(sync.PINNED_TOOLS["ksud"]["url"], "0" * 64)

    def release(self, family="kernelsu", changed=b""):
        base = f"https://github.com/{sync.REPOS[family]}/releases/download/v9/"
        content = {"manager.apk": apk(family, changed=changed), "ksuinit-aarch64": elf(),
                   "lkm-aarch64-android13-5.15_kernelsu.ko": elf("android13-5.15")}
        release = {"id": 9, "tag_name": "v9", "published_at": "2026-11-08T00:00:00Z",
                   "assets": [{"id": i, "name": name, "browser_download_url": base+name} for i, name in enumerate(content, 1)]}
        detector = sync.Detector(self.config, self.work, mock.Mock())
        detector.download = mock.Mock(side_effect=lambda url, *args: content.get(url.removeprefix(base), b"pinned-tool"))
        return detector, release, content

    def test_release_pairing_and_same_tag_fingerprint(self):
        detector, release, _ = self.release()
        item = detector.discover_release("kernelsu", "stable", release)
        self.assertIn("android13-5.15", item["modules"]); self.assertIn("init", item["files"])
        changed, new_release, _ = self.release(changed=b"updated-same-tag")
        self.assertNotEqual(changed.discover_release("kernelsu", "stable", new_release)["id"], item["id"])
        release["assets"] = [a for a in release["assets"] if not a["name"].endswith(".ko")]
        with self.assertRaises(sync.SyncError): detector.discover_release("kernelsu", "stable", release)

    def test_release_includes_prerelease_excludes_pr_debug(self):
        http = mock.Mock(); http.github.return_value = [
            {"tag_name": "v1", "published_at": "2026-11-01", "draft": False},
            {"tag_name": "v2-beta", "published_at": "2026-11-02", "prerelease": True},
            {"tag_name": "pr-123", "published_at": "2026-11-05"},
            {"tag_name": "debug-v3", "published_at": "2026-11-06"},
            {"tag_name": "draft-v4", "published_at": "2026-11-07", "draft": True}]
        detector = sync.Detector({}, self.work, http)
        self.assertEqual({channel: r["tag_name"] for channel, r in detector.release_candidates("magisk")},
                         {"stable": "v1", "beta": "v2-beta"})

    def test_immutable_path_validation(self):
        asset = self.make_set()["files"]["manager"]
        for changed in (dict(asset, cloudPath="/outside/x"), dict(asset, size=0), dict(asset, sha256="A" * 64),
                        dict(asset, cloudPath=asset["cloudPath"].replace("manager.apk", "../manager.apk"))):
            with self.assertRaises(sync.SyncError): sync.check_asset(changed)

    def test_openlist_restricted_base_path_and_token(self):
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_TOKEN": "private-token"}): remote = sync.OpenList(self.config)
        self.assertEqual(remote.api_path(sync.CLOUD_ROOT + "/magisk/file"), "/magisk/file")
        self.assertEqual(remote.api_path(sync.CLOUD_ROOT), "/")
        remote.user_base = "/"; self.assertEqual(remote.api_path(sync.CLOUD_ROOT), sync.CLOUD_ROOT)
        with self.assertRaises(sync.SyncError): remote.api_path("/outside")

    def test_openlist_login_does_not_use_public_host(self):
        http = mock.Mock(); http.get_json.return_value = {"code": 200, "data": {"token": "restricted-token"}}
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_USER": "u", "ROOT_SYNC_OPENLIST_PASSWORD": "private-password"}, clear=True):
            remote = sync.OpenList(self.config, http)
        self.assertEqual(remote.token, "restricted-token")
        self.assertEqual(http.get_json.call_args.args[0], "http://127.0.0.1:5244/api/auth/login")

    def test_openlist_rejects_proxy_and_preserves_netdisk_headers(self):
        http = mock.Mock()
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_TOKEN": "token"}): remote = sync.OpenList(self.config, http)
        http.get_json.return_value = {"code": 200, "data": {"raw_url": "https://public.example/proxy"}}
        with self.assertRaises(sync.SyncError): remote.direct_url(sync.CLOUD_ROOT + "/file")
        http.get_json.return_value = {"code": 200, "data": {"raw_url": "https://cdn.example/download?token=temporary",
            "header": {"User-Agent": ["Cloud-UA"], "Referer": "https://www.ilanzou.com/", "Authorization": "never-forward"}}}
        _, headers = remote.direct_url(sync.CLOUD_ROOT + "/file")
        self.assertEqual(headers, {"User-Agent": "Cloud-UA", "Referer": "https://www.ilanzou.com/"})

    def test_guest_resolution_uses_public_full_path_without_credentials(self):
        http = mock.Mock(); http.get_json.return_value = {"code": 200, "data": {"raw_url": "https://cdn.example/file"}}
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_TOKEN": "private-token"}): remote = sync.OpenList(self.config, http)
        path = sync.CLOUD_ROOT + "/magisk/file"; remote.direct_url(path, guest=True)
        self.assertEqual(http.get_json.call_args.args[0], self.config["openlistUrl"] + "/api/fs/get")
        self.assertEqual(json.loads(http.get_json.call_args.kwargs["data"])["path"], path)
        self.assertNotIn("Authorization", http.get_json.call_args.kwargs["headers"])
        http.get_json.return_value = {"code": 403, "message": "permission denied"}
        with self.assertRaises(sync.SyncError): remote.direct_url(path, guest=True)

    def test_upload_sends_stream_hash_headers_and_relative_path(self):
        http = mock.Mock(); http.get_json.return_value = {"code": 200}
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_TOKEN": "token"}): remote = sync.OpenList(self.config, http)
        item = self.make_set(); asset = item["files"]["manager"]
        remote.call = mock.Mock(return_value={"code": 500, "message": "not found"}); remote.mkdirs = mock.Mock(); remote.verify_remote = mock.Mock()
        remote.upload(asset, Path(self.config["stateDirectory"]) / "blobs" / asset["sha256"], self.work)
        headers = http.get_json.call_args.kwargs["headers"]
        self.assertEqual(headers["X-File-Sha256"], asset["sha256"]); self.assertEqual(headers["Overwrite"], "false")
        self.assertNotIn("%E7%A7%8B", headers["File-Path"]); self.assertEqual(headers["As-Task"], "false")
        remote.verify_remote.assert_called_once()

    def test_cloud_roundtrip_wrong_hash_fails(self):
        http = mock.Mock(); http.stream.return_value = {"size": 4, "sha256": "0" * 64}
        with mock.patch.dict(os.environ, {"ROOT_SYNC_OPENLIST_TOKEN": "token"}): remote = sync.OpenList(self.config, http)
        remote.call = mock.Mock(return_value={"code": 200}); remote.direct_url = mock.Mock(return_value=("https://cdn.example/x", {}))
        with self.assertRaises(sync.SyncError): remote.verify_remote(self.make_set()["files"]["manager"], self.work)

    def test_single_lock_prevents_parallel_sync(self):
        with sync.single_lock(self.work):
            with self.assertRaises(sync.SyncError):
                with sync.single_lock(self.work): pass
        with sync.single_lock(self.work): pass

    def test_config_rejects_remote_login_and_secret_public_urls(self):
        target = self.work / "config.json"
        for field, value in (("openlistLocalUrl", "http://public.example:5244"),
                             ("catalogUrl", "https://user:password@public.example/catalog"),
                             ("openlistUrl", "https://public.example/openlist"),
                             ("openlistUserBasePath", "/unrelated"),
                             ("catalogDirectory", str(self.work / "private/public"))):
            config = dict(self.config); config[field] = value; sync.write_json(target, config)
            with self.assertRaises(sync.SyncError): sync.load_config(target)

    def test_interactive_configuration_hides_and_quotes_credentials(self):
        import shlex
        path = self.work / "config.json"; sync.write_json(path, self.config)
        credentials = self.work / "credentials.env"; credentials.write_text('ROOT_SYNC_GITHUB_TOKEN="keep-existing-token"\n')
        secret = 'quote" dollar$ percent% backslash\\ end'
        output = io.StringIO()
        with mock.patch("builtins.input", side_effect=["https://new-public.example", "", "", "", "", "restricted"]), \
             mock.patch("getpass.getpass", return_value=secret), mock.patch("sys.stdout", output):
            sync.configure_interactively(self.config, path)
        saved = sync.read_json(path)
        self.assertEqual(saved["catalogUrl"], "https://new-public.example/d/root-resources/catalog-v1.json")
        self.assertNotIn(secret, output.getvalue()); self.assertNotIn(secret, path.read_text(encoding="utf-8"))
        lines = credentials.read_text().splitlines()
        password = next(line for line in lines if line.startswith("ROOT_SYNC_OPENLIST_PASSWORD="))
        self.assertEqual(shlex.split(password.split("=", 1)[1]), [secret])
        self.assertIn('ROOT_SYNC_GITHUB_TOKEN="keep-existing-token"', lines)
        if os.name != "nt": self.assertEqual(credentials.stat().st_mode & 0o777, 0o600)

    def test_interactive_configuration_rejects_newline_without_mutation(self):
        path = self.work / "config.json"; sync.write_json(path, self.config); original = path.read_bytes()
        credentials = self.work / "credentials.env"; credentials.write_text("old-credentials\n")
        with mock.patch("builtins.input", side_effect=["", "", "", "", "", "restricted"]), \
             mock.patch("getpass.getpass", return_value="bad\npassword"):
            with self.assertRaises(sync.SyncError): sync.configure_interactively(self.config, path)
        self.assertEqual(path.read_bytes(), original); self.assertEqual(credentials.read_text(), "old-credentials\n")

    def test_interactive_configuration_rejects_public_subpath_before_credentials(self):
        path = self.work / "config.json"; sync.write_json(path, self.config); original = path.read_bytes()
        with mock.patch("builtins.input", return_value="https://public.example/openlist"), \
             mock.patch("getpass.getpass") as password:
            with self.assertRaises(sync.SyncError): sync.configure_interactively(self.config, path)
        password.assert_not_called(); self.assertEqual(path.read_bytes(), original)
        self.assertFalse((self.work / "credentials.env").exists())

    def test_public_openlist_origin_accepts_optional_trailing_slash(self):
        path = self.work / "config.json"
        for url in ("https://public.example", "https://public.example/"):
            config = dict(self.config); config["openlistUrl"] = url; sync.write_json(path, config)
            self.assertEqual(sync.load_config(path)["openlistUrl"], url)

    def test_interactive_token_preserves_custom_public_catalog(self):
        path = self.work / "config.json"; config = dict(self.config); config["catalogUrl"] = "https://public.example/custom/catalog-v1.json"
        sync.write_json(path, config)
        with mock.patch("builtins.input", side_effect=["", "", "", "", "token"]), \
             mock.patch("getpass.getpass", return_value="private-token"):
            sync.configure_interactively(config, path)
        self.assertEqual(sync.read_json(path)["catalogUrl"], config["catalogUrl"])
        self.assertIn('ROOT_SYNC_OPENLIST_TOKEN="private-token"', (self.work / "credentials.env").read_text())

    def test_rsa_envelope_tamper_and_public_client_config(self):
        self.signing()
        client = sync.read_json(Path(self.config["catalogDirectory"]) / "root-resource-config.json")
        self.assertEqual(client["catalogUrl"], self.config["catalogUrl"]); self.assertIn("keys", client["trustedKeys"])
        self.assertNotIn("private", sync.canonical(client).decode())
        payload = {"schema": 1, "sequence": 5, "sets": []}
        envelope = sync.sign_payload(payload, "offline-test", Path(self.config["stateDirectory"]) / "keys/catalog-private.pem", self.work)
        trust = sync.read_json(Path(self.config["catalogDirectory"]) / "trust.json")
        self.assertEqual(sync.verify_envelope(envelope, trust, self.work), payload)
        envelope["payload"] = sync.b64(b'{"schema":1,"sequence":6,"sets":[]}')
        with self.assertRaises(sync.SyncError): sync.verify_envelope(envelope, trust, self.work)

    def test_success_only_publishes_after_all_uploads(self):
        self.signing(); item = self.make_set()
        report, cloud = self.run_sync(item)
        self.assertEqual(report["acceptedSetIds"], [item["id"]]); self.assertEqual(self.payload()["sets"], [item])
        self.assertEqual(cloud.return_value.upload.call_count, 2)

    def test_upload_failure_keeps_previous_and_renews_signature(self):
        self.signing(); old = self.make_set(index=1); self.run_sync(old)
        old_sequence = self.payload()["sequence"]; new = self.make_set(index=2)
        with mock.patch.dict(sync.REPOS, {"magisk": "topjohnwu/Magisk"}, clear=True), \
             mock.patch.object(sync.Detector, "release_candidates", return_value=[("stable", {})]), \
             mock.patch.object(sync.Detector, "discover_release", return_value=new), mock.patch.object(sync, "OpenList") as cloud:
            cloud.return_value.upload.side_effect = sync.SyncError("Cloud round-trip hash/byte-size mismatch")
            report = sync.sync_resources(self.config)
        self.assertEqual(self.payload()["sets"], [old]); self.assertGreater(self.payload()["sequence"], old_sequence)
        self.assertEqual(report["acceptedSetIds"], []); self.assertEqual(len(report["failures"]), 1)

    def test_first_run_can_fall_back_to_previous_compatible_release(self):
        self.signing(); item = self.make_set()
        with mock.patch.dict(sync.REPOS, {"magisk": "topjohnwu/Magisk"}, clear=True), \
             mock.patch.object(sync.Detector, "release_candidates", return_value=[("stable", {"id": 2}), ("stable", {"id": 1})]), \
             mock.patch.object(sync.Detector, "discover_release", side_effect=[sync.SyncError("incompatible payload"), item]), \
             mock.patch.object(sync, "OpenList"):
            report = sync.sync_resources(self.config)
        self.assertEqual(self.payload()["sets"], [item]); self.assertEqual(len(report["failures"]), 1)

    def test_expired_catalog_renews_even_when_upstream_unavailable(self):
        self.signing(); item = self.make_set(); self.run_sync(item)
        payload = self.payload(); payload["publishedAt"] = "2020-01-01T00:00:00Z"; payload["expiresAt"] = "2020-01-02T00:00:00Z"
        envelope = sync.sign_payload(payload, self.config["keyId"], Path(self.config["stateDirectory"]) / "keys/catalog-private.pem", self.work)
        sync.write_json(Path(self.config["catalogDirectory"]) / "catalog-v1.json", envelope)
        self.run_sync(fail=sync.SyncError("upstream unavailable"))
        self.assertEqual(self.payload()["sets"], [item]); self.assertGreater(self.payload()["expiresAt"], "2026-01-01")

    def test_first_run_without_complete_set_cannot_publish(self):
        self.signing()
        with self.assertRaises(sync.SyncError): self.run_sync(fail=sync.SyncError("missing module"))
        self.assertFalse((Path(self.config["catalogDirectory"]) / "catalog-v1.json").exists())

    def test_task_pinned_resource_set_remains_after_new_publication(self):
        self.signing(); old = self.make_set(index=1); self.run_sync(old); task = copy.deepcopy(self.payload()["sets"][0])
        new = self.make_set(index=2); self.run_sync(new)
        self.assertEqual(task, old); self.assertEqual({s["id"] for s in self.payload()["sets"]}, {old["id"], new["id"]})

    def test_cancelled_upload_never_replaces_previous_catalog(self):
        self.signing(); old = self.make_set(index=1); self.run_sync(old)
        target = Path(self.config["catalogDirectory"]) / "catalog-v1.json"; original = target.read_bytes()
        with mock.patch.dict(sync.REPOS, {"magisk": "topjohnwu/Magisk"}, clear=True), \
             mock.patch.object(sync.Detector, "release_candidates", return_value=[("stable", {})]), \
             mock.patch.object(sync.Detector, "discover_release", return_value=self.make_set(index=2)), mock.patch.object(sync, "OpenList") as cloud:
            cloud.return_value.upload.side_effect = KeyboardInterrupt()
            with self.assertRaises(KeyboardInterrupt): sync.sync_resources(self.config)
        self.assertEqual(target.read_bytes(), original)
        with sync.single_lock(Path(self.config["stateDirectory"])): pass

    def test_external_catalog_update_is_not_overwritten(self):
        self.signing(); self.run_sync(self.make_set())
        target = Path(self.config["catalogDirectory"]) / "catalog-v1.json"; original_sign = sync.sign_payload
        def sign(*args):
            result = original_sign(*args); target.write_bytes(b"external-catalog-update"); return result
        with mock.patch.object(sync, "sign_payload", side_effect=sign):
            with self.assertRaises(sync.SyncError): self.run_sync(fail=sync.SyncError("upstream unavailable"))
        self.assertEqual(target.read_bytes(), b"external-catalog-update")

    def test_retention_keeps_previous_and_kmi_coverage(self):
        items = [self.make_set(index=i) for i in range(1, 8)]
        old_kmi = self.make_set("kernelsu", index=1, kmi="android12-5.10")
        new_kmi = self.make_set("kernelsu", index=2)
        result = sync.retain_sets(items + [old_kmi, new_kmi])
        self.assertEqual(len([s for s in result if s["family"] == "magisk"]), 3)
        self.assertIn(old_kmi, result); self.assertIn(new_kmi, result)


if __name__ == "__main__": unittest.main()
