"""Offline protocol regression. No upstream/ILanZou/SSH calls, no device access."""
import base64
import contextlib
import copy
import datetime as dt
import gzip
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
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("root_resource_sync", ROOT / "scripts/root-resource-sync/sync.py")
sync = importlib.util.module_from_spec(SPEC); SPEC.loader.exec_module(sync)
if not os.environ.get("ROOT_SYNC_TEST_TEMP"):
    raise RuntimeError("Set ROOT_SYNC_TEST_TEMP to this task's dedicated project TEMP directory")
TEST_ROOT = Path(os.environ["ROOT_SYNC_TEST_TEMP"]).resolve()
require_root = (ROOT / "TEMP").resolve()
if not TEST_ROOT.is_relative_to(require_root):
    raise RuntimeError("Test output must remain in project TEMP")
TEST_ROOT.mkdir(parents=True, exist_ok=True)


def zipped(files):
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w") as archive:
        for name, data in files.items():
            info = zipfile.ZipInfo("safe"); info.filename = name
            archive.writestr(info, data)
    return output.getvalue()


def elf():
    value = bytearray(64); value[:6] = b"\x7fELF\x02\x01"; value[18:20] = b"\xb7\x00"
    return bytes(value)


def apk(family="magisk", version="31.0", code="31000"):
    files = {"AndroidManifest.xml": ('<manifest xmlns:android="http://schemas.android.com/apk/res/android" android:versionName="' + version + '" android:versionCode="' + code + '"/>').encode()}
    if family == "magisk":
        files.update({"assets/boot_patch.sh": b"overlay.d/sbin/magisk.xz overlay.d/sbin/init-ld.xz", "assets/stub.apk": b"stub",
                      "lib/arm64-v8a/libmagisk.so": elf(), "lib/arm64-v8a/libmagiskinit.so": elf(), "lib/arm64-v8a/libinit-ld.so": elf()})
    if family == "apatch": files["assets/kpimg"] = b"KP1158\0\0\0\x09\x0d\0" + bytes(64)
    return zipped(files)


class MockServer:
    def __init__(self):
        self.routes = {}; self.requests = []
        parent = self
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self): self.handle_request()
            def do_POST(self): self.handle_request()
            def do_PUT(self): self.handle_request()
            def handle_request(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                parent.requests.append((self.command, self.path, dict(self.headers), body))
                result = parent.routes.get((self.command, self.path), (404, b"not found"))
                if callable(result): result = result(body)
                code, data = result
                if not isinstance(data, bytes): data = sync.canonical(data)
                self.send_response(code); self.send_header("Content-Length", str(len(data))); self.end_headers(); self.wfile.write(data)
            def log_message(self, *args): pass
        self.server = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"
    def __enter__(self): self.thread.start(); return self
    def __exit__(self, *_): self.server.shutdown(); self.server.server_close(); self.thread.join()


class SyncTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="case-", dir=TEST_ROOT)
        self.work = Path(self.temp.name)
    def tearDown(self): self.temp.cleanup()

    def make_set(self, family="magisk", channel="stable", index=1, modules=None):
        detector = sync.Detector({}, self.work, sync.Http())
        sid = f"{family}-{channel}-{index}"
        files = {"manager": detector.asset(family, sid, "manager.apk", apk(family)),
                 "magiskboot": detector.asset(family, sid, "magiskboot.zip", zipped({"magiskboot.exe": b"MZfake"}))}
        if family in ("kernelsu", "sukisu"):
            files["ksud"] = detector.asset(family, sid, "ksud.exe", b"MZstub")
            files["init"] = detector.asset(family, sid, "ksuinit", elf())
        if family == "apatch": files["kptools"] = detector.asset(family, sid, "kptools.7z", b"fake7z")
        return {"id": sid, "family": family, "channel": channel, "version": "31.0", "versionCode": str(31000 + index),
                "publishedAt": sync.iso(sync.now() - dt.timedelta(days=20-index)), "source": {"repo": sync.REPOS[family]},
                "files": files, "modules": {k: detector.asset(family, sid, "kernelsu.ko", elf() + k.encode()) for k in modules or []},
                **({"kpVersion": "d09"} if family == "apatch" else {})}

    def bundle(self, items):
        assets = [a for s in items for a in [*s["files"].values(), *s["modules"].values()]]
        plan = {"schema": 1, "sets": items, "newSetIds": [s["id"] for s in items], "uploads": assets,
                "previous": None, "previousSequence": 0}
        sync.write_json(self.work / "plan.json", plan)
        return plan

    def test_canonical_and_base64(self):
        self.assertEqual(sync.canonical({"z": 1, "a": "秋白"}), '{"a":"秋白","z":1}'.encode())
        self.assertEqual(sync.unb64(sync.b64(b"\xff\x00")), b"\xff\x00")
        for value in ("a=", "a+", "a/", "a\n"):
            with self.assertRaises((sync.SyncError, ValueError)): sync.unb64(value)

    def test_official_permanent_urls(self):
        self.assertTrue(sync.official_url("https://github.com/tiann/KernelSU/releases/download/v3.3.1/ksud.exe"))
        for value in ("http://github.com/tiann/KernelSU/releases/download/v1/file", "https://evil.test/a/b/releases/download/v1/file",
                      "https://github.com/tiann/KernelSU/releases/download/v1/file?token=x", "https://github.com/other/repo/releases/download/v1/file"):
            self.assertFalse(sync.official_url(value))

    def test_zip_rejects_traversal_drive_links_and_duplicates(self):
        for name in ("../file", "/file", "C:/file", "a\\file", "a/../file", "aux.exe"):
            with self.subTest(name=name), zipfile.ZipFile(io.BytesIO(zipped({name: b"x"}))) as archive:
                with self.assertRaises(sync.SyncError): sync.safe_members(archive)
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            archive.writestr("A/file", "a"); archive.writestr("a/FILE", "b")
        with zipfile.ZipFile(io.BytesIO(data.getvalue())) as archive:
            with self.assertRaises(sync.SyncError): sync.safe_members(archive)
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            info = zipfile.ZipInfo("link"); info.external_attr = 0o120777 << 16; archive.writestr(info, "target")
        with zipfile.ZipFile(io.BytesIO(data.getvalue())) as archive:
            with self.assertRaises(sync.SyncError): sync.safe_members(archive)

    def test_apk_manifest_and_kp_version(self):
        self.assertEqual(sync.apk_metadata(apk(), "magisk"), ("31.0", "31000"))
        self.assertEqual(sync.kpimg_version(apk("apatch")), "0.13.9")
        with self.assertRaises(sync.SyncError): sync.apk_metadata(apk("kernelsu"), "magisk")
        with self.assertRaises(sync.SyncError): sync.apk_metadata(apk(version="@string/version"), "magisk")

    def test_axml_literal_metadata(self):
        strings = ["manifest", "versionName", "31.0", "versionCode"]
        pool = b""; offsets = []
        for value in strings:
            encoded = value.encode(); offsets.append(len(pool)); pool += bytes([len(value), len(encoded)]) + encoded + b"\0"
        header = 28; start = header + 4*len(strings)
        string_pool = struct.pack("<HHI", 1, header, start + len(pool)) + struct.pack("<IIIII", len(strings), 0, 256, start, 0) + b"".join(struct.pack("<I", o) for o in offsets) + pool
        attrs = struct.pack("<IIIHBBI", 0xffffffff, 1, 2, 8, 0, 3, 2) + struct.pack("<IIIHBBI", 0xffffffff, 3, 0xffffffff, 8, 0, 0x10, 31000)
        element = struct.pack("<HHI", 0x102, 16, 36 + len(attrs)) + struct.pack("<II", 1, 0xffffffff) + struct.pack("<IIHHHHHH", 0xffffffff, 0, 20, 20, 2, 0, 0, 0) + attrs
        xml = struct.pack("<HHI", 3, 8, 8+len(string_pool)+len(element)) + string_pool + element
        self.assertEqual(sync.axml_version(xml), ("31.0", "31000"))

    def test_manager_variant_selection(self):
        self.assertEqual(sync.choose_apk(["app-universal.apk", "app-arm64.apk", "app-debug.apk"]), "app-universal.apk")
        self.assertEqual(sync.choose_apk(["app-arm64.apk", "app-x86.apk"]), "app-arm64.apk")
        with self.assertRaises(sync.SyncError): sync.choose_apk(["a.apk", "b.apk"])
        with self.assertRaises(sync.SyncError): sync.choose_apk(["manager-spoofed.apk"])

    def test_http_github_token_and_pagination_mock(self):
        with MockServer() as server:
            server.routes[("GET", "/items?per_page=100&page=1")] = (200, [{"id": i} for i in range(100)])
            server.routes[("GET", "/items?per_page=100&page=2")] = (200, [{"id": 100}])
            http = sync.Http("read-only-test-token", api=server.url)
            self.assertEqual(len(http.pages("/items")), 101)
            self.assertEqual(server.requests[0][2]["Authorization"], "Bearer read-only-test-token")
            server.routes[("GET", "/bad")] = (200, b"not-json")
            with self.assertRaises(sync.SyncError): http.get_json(server.url + "/bad")

    def test_http_response_limit_and_bootstrap_404(self):
        with MockServer() as server:
            server.routes[("GET", "/large")] = (200, b"x" * 32)
            with self.assertRaises(sync.SyncError): sync.Http().request(server.url + "/large", limit=16)
            config = {"catalogUrl": server.url + "/missing"}
            with self.assertRaises(sync.SyncError): sync.get_previous(config, sync.Http(), self.work)
            config["allowBootstrap"] = True
            self.assertEqual(sync.get_previous(config, sync.Http(), self.work)[1]["sequence"], 0)

    def test_action_run_excludes_pr_foreign_and_wrong_workflow(self):
        good = {"id": 3, "conclusion": "success", "event": "push", "head_branch": "main", "head_repository": {"full_name": "tiann/KernelSU"}, "pull_requests": [], "path": ".github/workflows/build-manager.yml", "created_at": "2026-11-08"}
        bad = [dict(good, id=4, event="pull_request"), dict(good, id=5, head_repository={"full_name": "other/KernelSU"}), dict(good, id=6, path=".github/workflows/evil.yml")]
        api = mock.Mock(); api.pages.side_effect = [bad + [good], [{"id": 11}]]
        detector = sync.Detector({}, self.work, api)
        self.assertEqual(detector.action_run("kernelsu")[0]["id"], 3)

    def test_stable_lkm_complete_set_and_exact_names(self):
        family = "kernelsu"; base = "https://github.com/tiann/KernelSU/releases/download/v3.3.1/"
        payloads = {"KernelSU_v3.3.1.apk": apk(family), "lkm-aarch64-android13-5.15_kernelsu.ko": elf(), "ksuinit-aarch64": elf(), "ksud-x86_64-pc-windows-gnu.exe": b"MZengine"}
        assets = [{"id": i, "name": n, "browser_download_url": base+n} for i, n in enumerate(payloads, 1)]
        release = {"id": 9, "tag_name": "v3.3.1", "assets": assets, "published_at": "2026-11-08T00:00:00Z"}
        detector = sync.Detector({}, self.work, mock.Mock())
        detector.release = mock.Mock(return_value=release)
        detector.download = mock.Mock(side_effect=lambda u, *args: payloads[u.removeprefix(base)])
        detector.tool = mock.Mock(return_value=("magiskboot.zip", b"tool", "https://github.com/PinNaCode/magiskboot_build/releases/download/last-ci/tool.zip", {"assetId": 2}))
        result = detector.discover_one(family, "stable")
        self.assertEqual(list(result["modules"]), ["android13-5.15"])
        self.assertEqual(result["files"]["init"]["sha256"], sync.sha(elf()))
        changed = copy.deepcopy(release); changed["assets"] = [a for a in assets if not a["name"].endswith(".ko")]
        detector.release.return_value = changed
        with self.assertRaises(sync.SyncError): detector.discover_one(family, "stable")

    def test_dev_lkm_gzip_and_final_artifact_only(self):
        detector = sync.Detector({}, self.work, mock.Mock())
        selected = {"id": 9, "head_sha": "a"*40, "head_branch": "main", "run_attempt": 1, "created_at":"2026-11-07T00:00:00Z"}
        arts = [{"id": i, "name": n} for i, n in enumerate(["manager", "manager-gradle", "ksuinit-aarch64", "ksud-x86_64-pc-windows-gnu", "aarch64-android13-5.15-lkm"], 1)]
        detector.action_run = mock.Mock(return_value=(selected, arts))
        content = {"manager": {"final.apk": apk("kernelsu")}, "manager-gradle": {"wrong.apk": b"wrong"}, "ksuinit-aarch64": {"ksuinit": elf()}, "ksud-x86_64-pc-windows-gnu": {"ksud.exe": b"MZ"}, "aarch64-android13-5.15-lkm": {"android13-5.15_kernelsu.ko.gz": gzip.compress(elf())}}
        detector.artifact_content = mock.Mock(side_effect=lambda a: content[a["name"]])
        detector.tool = mock.Mock(return_value=("magiskboot.zip", b"tool", "https://github.com/PinNaCode/magiskboot_build/releases/download/last-ci/tool.zip", {"assetId": 2}))
        result = detector.discover_one("kernelsu", "dev")
        self.assertEqual(result["files"]["manager"]["name"], "final.apk")
        self.assertEqual(result["modules"]["android13-5.15"]["sha256"], sync.sha(elf()))
        self.assertNotIn("manager-gradle", [c.args[0]["name"] for c in detector.artifact_content.call_args_list])

    def test_bundle_integrity(self):
        item = self.make_set(); self.bundle([item]); sync.validate_bundle(self.work)
        blob = self.work / "blobs" / item["files"]["manager"]["sha256"]; blob.write_bytes(b"tampered")
        with self.assertRaises(sync.SyncError): sync.validate_bundle(self.work)

    def test_immutable_paths_and_size_constraints(self):
        item = self.make_set(); asset = item["files"]["manager"]
        for changed in (dict(asset, cloudPath="/outside/file"), dict(asset, size=0), dict(asset, size=sync.MAX_ASSET+1), dict(asset, sha256="A"*64), dict(asset, cloudPath=asset["cloudPath"].replace("manager.apk", "../manager.apk"))):
            with self.assertRaises(sync.SyncError): sync.check_asset(changed)

    def test_retention_recent_and_kmi_coverage_deterministic(self):
        items = [self.make_set(index=i) for i in range(1, 8)]
        old_kmi = self.make_set("kernelsu", index=1, modules=["android12-5.10"])
        new_kmi = self.make_set("kernelsu", index=2, modules=["android13-5.15"])
        result = sync.retain_sets(items+[old_kmi,new_kmi])
        self.assertEqual({s["id"] for s in result if s["family"] == "magisk"}, {s["id"] for s in items[-3:]})
        self.assertIn(old_kmi, result); self.assertIn(new_kmi, result)
        self.assertEqual(result, sync.retain_sets(list(reversed(items+[old_kmi,new_kmi]))))

    def test_same_version_replacement_prefers_new_hash_publication(self):
        old = self.make_set(index=1); new = self.make_set(index=2)
        new["versionCode"] = old["versionCode"]
        result = sync.retain_sets([new,old], per_channel=1)
        self.assertEqual(result[0]["id"], new["id"])

    def test_detect_preserves_prior_and_renews_after_all_candidates_fail(self):
        old = self.make_set(); payload = {"sequence": 8, "sets": [old]}
        with mock.patch.object(sync, "get_previous", return_value=({"signed": "previous"}, payload)), mock.patch.object(sync.Detector, "discover_one", side_effect=sync.SyncError("changed layout")):
            plan = sync.detect({}, self.work, sync.Http())
        self.assertEqual(plan["sets"], [old]); self.assertEqual(plan["newSetIds"], [])
        self.assertEqual(len(plan["discoveryFailures"]), 8)
        self.assertTrue((self.work / "windows-report.json").exists())

    def test_openlist_mock_api_sends_refresh_and_rejects_proxy(self):
        with MockServer() as server:
            server.routes[("POST", "/api/fs/get")] = (200, {"code": 200, "data": {"raw_url": "http://127.0.0.1/proxy"}})
            server.routes[("POST", "/api/fs/list")] = (200, {"code": 200, "data": {}})
            client = sync.OpenList(server.url, "private-test-token")
            with self.assertRaises(sync.SyncError): client.verify_remote(self.make_set()["files"]["manager"])
            self.assertTrue(json.loads(server.requests[0][3])["refresh"])
            self.assertEqual(server.requests[0][2]["Authorization"], "private-test-token")

    def test_cloud_roundtrip_hash_uses_resolved_headers(self):
        asset = self.make_set()["files"]["manager"]
        http = mock.Mock(); http.get_json.side_effect = [{"code":200}, {"code":200,"data":{"raw_url":"https://cdn.example/file?token=short", "header":{"User-Agent":["Cloud-UA"],"Referer":"https://www.ilanzou.com/"}}}]
        http.request.return_value = (self.work / "blobs" / asset["sha256"]).read_bytes()
        sync.OpenList("http://server.example", http=http).verify_remote(asset)
        self.assertEqual(http.request.call_args.kwargs["headers"]["User-Agent"], "Cloud-UA")
        http.get_json.side_effect = [{"code":200}, {"code":200,"data":{"raw_url":"https://cdn.example/file"}}]; http.request.return_value=b"bad"
        with self.assertRaises(sync.SyncError): sync.OpenList("http://server.example", http=http).verify_remote(asset)

    def test_clean_tool_environment_has_no_publish_secrets(self):
        with mock.patch.dict(os.environ, {"CATALOG_SIGNING_KEY":"secret", "DEPLOY_SSH_KEY":"ssh", "GITHUB_TOKEN":"token", "ILANZOU_PASSWORD":"pw"}):
            env = sync.clean_tool_env(self.work)
        self.assertNotIn("CATALOG_SIGNING_KEY", env); self.assertNotIn("DEPLOY_SSH_KEY", env); self.assertNotIn("GITHUB_TOKEN", env)
        self.assertEqual(env["MSYS2_ARG_CONV_EXCL"], "*")

    def test_cli_crlf_is_normalized(self):
        output = sync.run([sys.executable, "-c", "import sys;sys.stdout.buffer.write(b'Path = win/kptools.exe\\r\\nSize = 42\\r\\n')"])
        self.assertEqual(output, "Path = win/kptools.exe\nSize = 42")

    def test_publish_refuses_mismatched_windows_report_before_upload(self):
        self.bundle([self.make_set()]); sync.write_json(self.work / "windows-report.json", {"schema":1,"platform":"windows","planSha256":"wrong"})
        with mock.patch.object(sync, "local_openlist") as upload:
            with self.assertRaises(sync.SyncError): sync.publish({}, self.work, sync.Http())
            upload.assert_not_called()

    def test_publish_renews_without_upload_and_preserves_previous(self):
        item = self.make_set(); previous = {"algorithm":"RS256","payload":"old","signature":"old","keyId":"test"}
        plan = {"schema":1,"sets":[item],"newSetIds":[],"uploads":[],"previous":previous,"previousSequence":9}
        sync.write_json(self.work/"plan.json",plan)
        sync.write_json(self.work/"windows-report.json",{"schema":1,"platform":"windows","planSha256":sync.sha((self.work/"plan.json").read_bytes()),"checkedHashes":[],"acceptedSetIds":[],"rejectedSets":[],"kpVersions":{}})
        sync.write_json(self.work/"trust.json",{"keys":[]})
        config = {"catalogUrl":"http://catalog.example/current","openlistUrl":"http://catalog.example","keyId":"test","trustFile":str(self.work/"trust.json")}
        http = mock.Mock(); envelope = {"new":"signed"}; http.get_json.return_value=envelope
        with mock.patch.object(sync,"get_previous",return_value=(previous,{"sequence":9,"sets":[item]})), mock.patch.object(sync,"sign_payload",return_value=envelope) as sign, mock.patch.object(sync,"verify_envelope"), mock.patch.object(sync,"deploy_catalog") as deploy, mock.patch.object(sync,"local_openlist") as upload, mock.patch.dict(os.environ,{"CATALOG_SIGNING_KEY":"private-stub"}):
            self.assertEqual(sync.publish(config,self.work,http),envelope)
            upload.assert_not_called(); deploy.assert_called_once()
            payload=sign.call_args.args[0]; self.assertGreater(payload["sequence"],9); self.assertEqual(payload["sets"],[item])
            self.assertEqual(deploy.call_args.args[3],previous)
        self.assertFalse((self.work/"private-signing.pem").exists())

    def test_publish_cloud_failure_never_signs_or_deploys(self):
        item=self.make_set(); plan=self.bundle([item]); sync.write_json(self.work/"windows-report.json",{"schema":1,"platform":"windows","planSha256":sync.sha((self.work/"plan.json").read_bytes()),"checkedHashes":sorted({a["sha256"] for a in plan["uploads"]}),"acceptedSetIds":[item["id"]],"rejectedSets":[],"kpVersions":{}})
        local=mock.Mock(); context=mock.MagicMock(); context.__enter__.return_value=(local,sync.CLOUD_ROOT.rsplit('/',1)[0])
        remote=mock.Mock(); remote.verify_remote.side_effect=sync.SyncError("cloud hash differs")
        with mock.patch.object(sync,"get_previous",return_value=(None,{"sequence":0,"sets":[]})), mock.patch.object(sync,"local_openlist",return_value=context), mock.patch.object(sync,"OpenList",return_value=remote), mock.patch.object(sync,"sign_payload") as sign, mock.patch.object(sync,"deploy_catalog") as deploy, mock.patch.object(sync.time,"sleep"):
            with self.assertRaises(sync.SyncError):sync.publish({"openlistUrl":"http://remote.example"},self.work,sync.Http())
            sign.assert_not_called();deploy.assert_not_called();self.assertEqual(remote.verify_remote.call_count,5)

    def test_ssh_strict_hostkey_and_safe_remote_arguments(self):
        config = {"ssh":{"host":"server.example", "port":22, "user":"root-resource-sync", "directory":"/srv/root-resources"}}
        with mock.patch.dict(os.environ, {"DEPLOY_SSH_KEY":"private-test-key", "DEPLOY_KNOWN_HOSTS":"server.example ssh-ed25519 test"}), mock.patch.object(sync, "run") as command:
            sync.deploy_catalog(config, {"test":"envelope"}, self.work)
        self.assertEqual(command.call_count, 2)
        self.assertIn("StrictHostKeyChecking=yes", command.call_args_list[0].args[0])
        self.assertIn("os.replace", command.call_args_list[1].args[0][-1])
        self.assertFalse((self.work/"ssh-key").exists())
        config["ssh"]["directory"] = "/srv/a; touch /tmp/no"
        with self.assertRaises(sync.SyncError): sync.deploy_catalog(config, {}, self.work)

    def test_rsa_3072_envelope_sign_and_tamper(self):
        executable = shutil.which("openssl")
        if not executable:
            candidate = Path("C:/Program Files/Git/usr/bin/openssl.exe")
            executable = str(candidate) if candidate.exists() else None
        if not executable: self.skipTest("OpenSSL CLI unavailable")
        original = sync.run
        def command(args, **kw):
            if args[0] == "openssl": args = [executable, *args[1:]]
            return original(args, **kw)
        with mock.patch.object(sync, "run", side_effect=command):
            keys = sync.keygen(self.work/"keys", "offline-test")
            payload = {"schema":1,"sequence":5,"sets":[]}
            envelope = sync.sign_payload(payload,"offline-test",keys/"catalog-private.pem",self.work)
            self.assertEqual(sync.verify_envelope(envelope,sync.read_json(keys/"trust.json"),self.work),payload)
            envelope["payload"] = sync.b64(b'{"schema":1,"sequence":6,"sets":[]}')
            with self.assertRaises(sync.SyncError): sync.verify_envelope(envelope,sync.read_json(keys/"trust.json"),self.work)


if __name__ == "__main__": unittest.main()
