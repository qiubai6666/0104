#!/usr/bin/env python3
"""Root resource mirroring. Python 3.11+, stdlib; OpenSSL/7z/SSH are CLI tools.

Discovery never executes upstream binaries. Windows verification has no publish
credentials. Only publish signs and uploads, and it never executes new tools.
"""
from __future__ import annotations

import argparse
import base64
import contextlib
import datetime as dt
import gzip
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import secrets
import shlex
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

MAX_ASSET = 128 * 1024 * 1024
MAX_CATALOG = 2 * 1024 * 1024
CLOUD_ROOT = "/A秋白工作室/Root管理器/auto-resources"
REPOS = {"magisk": "topjohnwu/Magisk", "kernelsu": "tiann/KernelSU",
         "sukisu": "SukiSU-Ultra/SukiSU-Ultra", "apatch": "bmax121/APatch"}
OFFICIAL_REPOS = set(REPOS.values()) | {"PinNaCode/magiskboot_build", "bmax121/KernelPatch"}
KMI = re.compile(r"android\d{1,2}-\d{1,2}\.\d{1,2}")
HEX = re.compile(r"[0-9a-f]{64}")


class SyncError(Exception):
    """Operator-readable error without response bodies, URLs, or credentials."""


def require(condition, message):
    if not condition:
        raise SyncError(message)


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("utf-8")


def read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def write_json(path, value):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(canonical(value))


def sha(data):
    return hashlib.sha256(data).hexdigest()


def b64(data):
    return base64.urlsafe_b64encode(data).decode("ascii").rstrip("=")


def unb64(value):
    require(isinstance(value, str) and re.fullmatch(r"[A-Za-z0-9_-]+", value), "Invalid base64url")
    decoded = base64.urlsafe_b64decode(value + "=" * (-len(value) % 4))
    require(b64(decoded) == value, "Noncanonical base64url")
    return decoded


def now():
    return dt.datetime.now(dt.timezone.utc).replace(microsecond=0)


def iso(value):
    return value.isoformat().replace("+00:00", "Z")


def component(value):
    return (isinstance(value, str) and 0 < len(value) <= 128 and value not in (".", "..")
            and value == value.strip() and not value.endswith(".")
            and not re.search(r'[\x00-\x1f\x7f\\/:*?"<>|%]', value)
            and not re.match(r"(?i)^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)", value))


def official_url(value):
    p = urllib.parse.urlsplit(value)
    parts = p.path.split("/")
    return (p.scheme == "https" and p.hostname == "github.com" and p.port in (None, 443)
            and not p.username and not p.password and not p.query and not p.fragment
            and len(parts) == 7 and "/".join(parts[1:3]) in OFFICIAL_REPOS
            and parts[3:5] == ["releases", "download"]
            and all(component(urllib.parse.unquote(x)) for x in parts[1:]))


class SafeRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        parsed = urllib.parse.urlsplit(newurl)
        require(parsed.scheme == "https" and not parsed.username and not parsed.password,
                "Rejected insecure download redirect")
        redirected = super().redirect_request(req, fp, code, msg, headers, newurl)
        if redirected and parsed.hostname != urllib.parse.urlsplit(req.full_url).hostname:
            redirected.remove_header("Authorization")
        return redirected


class Http:
    def __init__(self, token="", api="https://api.github.com"):
        self.token, self.api = token, api.rstrip("/")
        self.opener = urllib.request.build_opener(SafeRedirect())

    def request(self, url, *, data=None, method=None, headers=None, limit=MAX_ASSET, allow404=False):
        h = {"User-Agent": "OrangeTools-root-resource-sync/1", "Accept-Encoding": "identity"}
        h.update(headers or {})
        # Tokens are only attached to this exact API origin, never release/CDN URLs.
        if self.token and urllib.parse.urlsplit(url).netloc == urllib.parse.urlsplit(self.api).netloc:
            h["Authorization"] = "Bearer " + self.token
        req = urllib.request.Request(url, data=data, method=method, headers=h)
        attempts = 1 if method == "PUT" else 3
        for attempt in range(attempts):
            try:
                with self.opener.open(req, timeout=90) as response:
                    content = response.read(limit + 1)
                    require(len(content) <= limit, "HTTP response exceeds configured limit")
                    return content
            except urllib.error.HTTPError as error:
                error.close()
                if error.code == 404 and allow404:
                    return None
                if error.code in (429, 500, 502, 503, 504) and attempt + 1 < attempts:
                    time.sleep(2 ** attempt)
                    continue
                raise SyncError(f"HTTP request failed ({error.code}); check permissions/rate limits") from None
            except (urllib.error.URLError, TimeoutError, OSError):
                if attempt + 1 < attempts:
                    time.sleep(2 ** attempt)
                    continue
                raise SyncError("HTTP transport failed; no publication was performed") from None

    def get_json(self, url, **kw):
        content = self.request(url, limit=MAX_CATALOG, **kw)
        if content is None:
            return None
        try:
            return json.loads(content)
        except (ValueError, UnicodeError):
            raise SyncError("Server returned invalid JSON") from None

    def github(self, path):
        return self.get_json(self.api + path, headers={"Accept": "application/vnd.github+json", "X-GitHub-Api-Version": "2022-11-28"})

    def pages(self, path, key=None, maximum=10):
        result = []
        for page in range(1, maximum + 1):
            data = self.github(path + ("&" if "?" in path else "?") + f"per_page=100&page={page}")
            items = data[key] if key else data
            require(isinstance(items, list), "GitHub API schema changed")
            result.extend(items)
            if len(items) < 100:
                return result
        raise SyncError("GitHub pagination exceeds safety limit")


def run(args, *, cwd=None, env=None, allowed=(0,), input_data=None):
    try:
        result = subprocess.run([str(x) for x in args], cwd=cwd, env=env, input=input_data,
                                capture_output=True, timeout=90, check=False)
    except (OSError, subprocess.TimeoutExpired):
        raise SyncError("Required CLI failed to start or timed out: " + Path(args[0]).name) from None
    require(result.returncode in allowed, "CLI validation failed: " + Path(args[0]).name)
    return (result.stdout + result.stderr).decode("utf-8", errors="replace").replace("\r\n", "\n").strip()


def der_length(size):
    return bytes([size]) if size < 128 else bytes([0x80 + (size.bit_length() + 7) // 8]) + size.to_bytes((size.bit_length() + 7) // 8, "big")


def der(tag, data):
    return bytes([tag]) + der_length(len(data)) + data


def public_pem(key):
    values = []
    for field in ("modulus", "exponent"):
        data = unb64(key[field]); require(data and data[0] != 0, "Invalid RSA integer")
        values.append(der(2, (b"\0" if data[0] & 128 else b"") + data))
    require(len(unb64(key["modulus"])) == 384, "Signing key must be RSA-3072")
    spki = der(0x30, bytes.fromhex("300d06092a864886f70d0101010500") + der(3, b"\0" + der(0x30, b"".join(values))))
    encoded = base64.b64encode(spki).decode()
    return "-----BEGIN PUBLIC KEY-----\n" + "\n".join(encoded[i:i + 64] for i in range(0, len(encoded), 64)) + "\n-----END PUBLIC KEY-----\n"


def verify_envelope(envelope, keys, work):
    require(isinstance(envelope, dict) and envelope.get("algorithm") == "RS256", "Invalid signed envelope")
    matching = [key for key in keys.get("keys", []) if key.get("id") == envelope.get("keyId")]
    require(len(matching) == 1, "Catalog signing key is not trusted")
    content, signature = unb64(envelope["payload"]), unb64(envelope["signature"])
    require(len(content) <= MAX_CATALOG and len(signature) == 384, "Invalid signed payload size")
    directory = Path(work) / "signature-check"; directory.mkdir(parents=True, exist_ok=True)
    (directory / "key.pem").write_text(public_pem(matching[0]), encoding="ascii")
    (directory / "payload").write_bytes(content); (directory / "signature").write_bytes(signature)
    run(["openssl", "dgst", "-sha256", "-verify", directory / "key.pem", "-signature", directory / "signature", directory / "payload"])
    payload = json.loads(content)
    require(payload.get("schema") == 1 and type(payload.get("sequence")) is int
            and 0 < payload["sequence"] < 2 ** 53 and isinstance(payload.get("sets"), list), "Invalid previous catalog")
    return payload


def get_previous(config, http, work):
    envelope = http.get_json(config["catalogUrl"], allow404=True)
    if envelope is None:
        require(config.get("allowBootstrap") is True, "No previous catalog; set allowBootstrap=true only for first publication")
        return None, {"schema": 1, "sequence": 0, "sets": []}
    keys = read_json(config["trustFile"])
    return envelope, verify_envelope(envelope, keys, work)


def safe_members(archive):
    total = 0; seen = set()
    require(len(archive.infolist()) <= 4096, "ZIP member count exceeds limit")
    for info in archive.infolist():
        path = PurePosixPath(info.filename)
        require(info.filename == info.orig_filename and not path.is_absolute() and ".." not in path.parts and "\\" not in info.orig_filename
                and not re.match(r"^[A-Za-z]:", info.filename)
                and not stat.S_ISLNK(info.external_attr >> 16), "Unsafe ZIP member")
        normalized = str(path).casefold()
        require(normalized not in seen and all(component(p) for p in path.parts), "Duplicate/unsafe ZIP member name")
        seen.add(normalized)
        total += info.file_size
        require(info.file_size <= MAX_ASSET and total <= 512 * 1024 * 1024, "ZIP expansion exceeds limit")
    return [i for i in archive.infolist() if not i.is_dir()]


def gunzip(data):
    with gzip.GzipFile(fileobj=io.BytesIO(data)) as stream:
        expanded = stream.read(MAX_ASSET + 1)
    require(len(expanded) <= MAX_ASSET, "Expanded module exceeds limit")
    return expanded


def choose_apk(names):
    names = [n for n in names if n.lower().endswith(".apk") and not re.search(r"(?i)debug|spoof", n)]
    if len(names) > 1:
        arm64 = [n for n in names if re.search(r"(?i)(?:arm64|aarch64)", n)]
        universal = [n for n in names if "universal" in n.lower()]
        names = universal if len(universal) == 1 else arm64
    require(len(names) == 1, "Expected exactly one release/arm64 manager APK; upstream layout changed")
    return names[0]


def axml_version(data):
    """Read literal manifest version metadata, never guess it from APK names."""
    if data.lstrip().startswith(b"<"):
        import xml.etree.ElementTree as ET
        root = ET.fromstring(data); ns = "{http://schemas.android.com/apk/res/android}"
        return root.attrib.get(ns + "versionName", ""), root.attrib.get(ns + "versionCode", "")
    require(len(data) >= 8 and struct.unpack_from("<H", data)[0] == 3, "APK manifest is not Android binary XML")
    strings = []; position = struct.unpack_from("<H", data, 2)[0]
    while position + 8 <= len(data):
        kind, header, size = struct.unpack_from("<HHI", data, position)
        require(size >= header >= 8 and position + size <= len(data), "Invalid Android XML chunk")
        if kind == 1:
            count, _, flags, start, _ = struct.unpack_from("<IIIII", data, position + 8)
            require(count <= 100000, "Android string pool exceeds limit")
            def length(cursor, utf8):
                if utf8:
                    first = data[cursor]
                    return (((first & 127) << 8) | data[cursor + 1], cursor + 2) if first & 128 else (first, cursor + 1)
                first = struct.unpack_from("<H", data, cursor)[0]
                return (((first & 32767) << 16) | struct.unpack_from("<H", data, cursor + 2)[0], cursor + 4) if first & 32768 else (first, cursor + 2)
            for index in range(count):
                offset = struct.unpack_from("<I", data, position + header + index * 4)[0]
                cursor = position + start + offset
                _, cursor = length(cursor, bool(flags & 256))
                if flags & 256:
                    amount, cursor = length(cursor, True); value = data[cursor:cursor + amount].decode("utf-8")
                else:
                    amount = _; value = data[cursor:cursor + amount * 2].decode("utf-16le")
                strings.append(value)
        elif kind == 0x102:
            name = struct.unpack_from("<I", data, position + 20)[0]
            if name < len(strings) and strings[name] == "manifest":
                attr_start, attr_size, count = struct.unpack_from("<HHH", data, position + 24)
                require(attr_size >= 20 and count <= 512, "Invalid manifest attributes")
                found = {}
                for index in range(count):
                    cursor = position + 16 + attr_start + index * attr_size
                    _, name, raw, _, _, value_type, value = struct.unpack_from("<IIIHBBI", data, cursor)
                    require(name < len(strings), "Invalid manifest attribute name")
                    if strings[name] in ("versionName", "versionCode"):
                        found[strings[name]] = strings[raw] if raw != 0xffffffff and raw < len(strings) else strings[value] if value_type == 3 and value < len(strings) else str(value) if value_type in (0x10, 0x11) else ""
                return found.get("versionName", ""), found.get("versionCode", "")
        position += size
    raise SyncError("APK has no manifest version metadata")


def apk_metadata(data, family):
    with zipfile.ZipFile(io.BytesIO(data)) as apk:
        names = [i.filename for i in safe_members(apk)]
        require("AndroidManifest.xml" in names, "APK manifest missing")
        version, code = axml_version(apk.read("AndroidManifest.xml"))
        require(component(version) and re.fullmatch(r"\d{1,18}", code), "APK version is unresolved; upstream layout changed")
        if family == "apatch":
            require("assets/kpimg" in names and apk.getinfo("assets/kpimg").file_size > 0, "APatch APK is missing kpimg")
        elif family == "magisk":
            require(all(n in names for n in ("assets/boot_patch.sh", "assets/stub.apk", "lib/arm64-v8a/libmagiskinit.so", "lib/arm64-v8a/libmagisk.so", "lib/arm64-v8a/libinit-ld.so")), "Magisk APK patch payload changed")
        return version, code


def kpimg_version(apk_data):
    # KernelPatch kernel/include/preset.h: magic[8], version{_,patch,minor,major}.
    # Windows kptools -v -k independently confirms this before publication.
    with zipfile.ZipFile(io.BytesIO(apk_data)) as archive:
        data = archive.read("assets/kpimg")
    require(len(data) >= 64 and data[:8] == b"KP1158\0\0", "Unknown KernelPatch preset header; do not guess a tool version")
    patch, minor, major = data[9:12]
    require((major, minor, patch) != (0, 0, 0), "Invalid KernelPatch preset version")
    return f"{major}.{minor}.{patch}"


class Detector:
    def __init__(self, config, directory, http):
        self.config, self.directory, self.http = config, Path(directory), http
        self.blobs = self.directory / "blobs"; self.blobs.mkdir(parents=True, exist_ok=True)
        self.uploads = {}; self.raw_cache = {}; self.tool_cache = {}

    def download(self, url, digest=None):
        if url not in self.raw_cache:
            data = self.http.request(url)
            require(0 < len(data) <= MAX_ASSET, "Upstream asset size invalid")
            self.raw_cache[url] = data
        data = self.raw_cache[url]
        if digest:
            require(HEX.fullmatch(digest) and sha(data) == digest, "Upstream asset digest mismatch")
        return data

    def asset(self, family, set_id, name, data, url=None):
        require(component(name) and 0 < len(data) <= MAX_ASSET, "Invalid canonical asset")
        digest = sha(data)
        asset = {"name": name, "sha256": digest, "size": len(data),
                 "cloudPath": f"{CLOUD_ROOT}/{family}/{set_id}/{digest}/{name}"}
        if url:
            require(official_url(url), "Not a permanent official release URL")
            asset["officialUrl"] = url
        (self.blobs / digest).write_bytes(data)
        self.uploads[asset["cloudPath"]] = asset
        return asset

    def release_assets(self, release):
        require(not release.get("draft") and isinstance(release.get("assets"), list), "Malformed GitHub release")
        assets = release["assets"]
        require(all(type(a.get("id")) is int and component(a.get("name")) and official_url(a.get("browser_download_url", "")) for a in assets), "Release asset identity changed")
        return assets

    def release(self, repo, predicate):
        items = self.http.pages(f"/repos/{repo}/releases", maximum=3)
        matches = [r for r in items if not r.get("draft") and predicate(r)]
        require(matches, f"No matching official release: {repo}")
        return max(matches, key=lambda r: r.get("published_at") or r.get("created_at") or "")

    def tool(self, role, version=None):
        cache_key = (role, version)
        if cache_key in self.tool_cache:
            return self.tool_cache[cache_key]
        if role == "magiskboot":
            release = self.http.github("/repos/PinNaCode/magiskboot_build/releases/tags/last-ci")
            matches = [a for a in self.release_assets(release) if re.fullmatch(r"magiskboot-.+-windows-mingw-w64-ucrt-x86_64-standalone\.zip", a["name"])]
        else:
            require(re.fullmatch(r"\d+\.\d+\.\d+", version or ""), "KernelPatch version must be read from APK kpimg")
            release = self.http.github("/repos/bmax121/KernelPatch/releases/tags/" + version)
            matches = [a for a in self.release_assets(release) if a["name"] == "kptools-msys2-win.7z"]
        require(len(matches) == 1, f"Expected exactly one {role} Windows archive")
        item = matches[0]; digest = item.get("digest", "") or ""
        data = self.download(item["browser_download_url"], digest.removeprefix("sha256:") if digest else None)
        value = (item["name"], data, item["browser_download_url"], {"repo": "PinNaCode/magiskboot_build" if role == "magiskboot" else "bmax121/KernelPatch", "releaseId": release["id"], "tag": release["tag_name"], "assetId": item["id"], "updatedAt": item.get("updated_at"), "sha256": sha(data)})
        self.tool_cache[cache_key] = value
        return value

    def artifact_content(self, artifact):
        require(not artifact.get("expired") and type(artifact.get("id")) is int, "Required Actions artifact expired")
        data = self.download(artifact["archive_download_url"])
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            return {i.filename: archive.read(i) for i in safe_members(archive)}

    def action_run(self, family):
        repo = REPOS[family]
        workflow = "build.yml" if family == "apatch" else "build-manager.yml"
        runs = self.http.pages(f"/repos/{repo}/actions/workflows/{workflow}/runs?status=success&event=push", "workflow_runs", maximum=2)
        matches = [r for r in runs if r.get("conclusion") == "success" and r.get("event") == "push"
                   and r.get("head_branch") in (("main",) if family == "apatch" else ("main", "dev"))
                   and r.get("head_repository", {}).get("full_name") == repo and not r.get("pull_requests")
                   and r.get("path") == ".github/workflows/" + workflow]
        require(matches, f"No successful non-PR upstream manager run: {repo}")
        selected = max(matches, key=lambda r: (r.get("created_at", ""), r["id"]))
        return selected, self.http.pages(f"/repos/{repo}/actions/runs/{selected['id']}/artifacts", "artifacts")

    def discover_one(self, family, channel):
        repo = REPOS[family]; modules = {}; files = {}; artifact_ids = []
        if channel == "stable" or family == "magisk":
            release = self.release(repo, lambda r: (not r.get("prerelease") and re.fullmatch(r"v?\d+(?:\.\d+)*(?:-r\d+)?", r.get("tag_name", ""))) if channel == "stable" else self.release(repo, lambda r: r.get("tag_name", "").startswith("canary") or r.get("prerelease") and re.fullmatch(r"v\d+(?:\.\d+)*", r.get("tag_name", ""))))
            if family == "magisk" and channel != "stable":
                channel = "canary" if release["tag_name"].startswith("canary") else "beta"
            assets = self.release_assets(release)
            apk_name = choose_apk([a["name"] for a in assets]); selected = next(a for a in assets if a["name"] == apk_name)
            files["manager"] = (apk_name, self.download(selected["browser_download_url"]), selected["browser_download_url"])
            source = {"repo": repo, "kind": "release", "releaseId": release["id"], "tag": release["tag_name"],
                      "managerAssetId": selected["id"], "managerUpdatedAt": selected.get("updated_at"), "originPublishedAt": release.get("published_at")}
            source_id = "r" + str(release["id"])
            manager_published = release.get("published_at")
            if family in ("kernelsu", "sukisu"):
                for asset in assets:
                    name = asset["name"]
                    if re.fullmatch(r"(?:lkm-aarch64-)?android\d{1,2}-\d{1,2}\.\d{1,2}_kernelsu\.ko(?:\.gz)?", name):
                        kmi = KMI.search(name).group(); data = self.download(asset["browser_download_url"])
                        if name.endswith(".gz"): data = gunzip(data)
                        require(kmi not in modules, "Duplicate release KMI module")
                        modules[kmi] = (name.removesuffix(".gz"), data, None if name.endswith(".gz") else asset["browser_download_url"])
                    elif name in ("ksuinit-aarch64", "ksuinit"):
                        files["init"] = (name, self.download(asset["browser_download_url"]), asset["browser_download_url"])
                    elif name == "ksud-x86_64-pc-windows-gnu.exe" and family == "kernelsu":
                        files["ksud"] = (name, self.download(asset["browser_download_url"]), asset["browser_download_url"])
        else:
            selected, artifacts = self.action_run(family)
            exact = "APatch-Release" if family == "apatch" else "manager" if family == "kernelsu" else "Manager"
            manager_artifacts = [a for a in artifacts if a["name"] == exact]
            require(len(manager_artifacts) == 1, "Final manager artifact missing/ambiguous; refusing gradle/debug/spoofed fallback")
            contents = self.artifact_content(manager_artifacts[0]); apk_name = choose_apk(list(contents))
            files["manager"] = (PurePosixPath(apk_name).name, contents[apk_name], None)
            for artifact in artifacts:
                name = artifact["name"]; role = None
                if name == "ksuinit-aarch64": role = "init"
                if name == "ksud-x86_64-pc-windows-gnu" and family == "kernelsu": role = "ksud"
                module = re.fullmatch(r"aarch64-(android\d{1,2}-\d{1,2}\.\d{1,2})-lkm", name)
                if not role and not module: continue
                parts = self.artifact_content(artifact)
                expected = [p for p in parts if PurePosixPath(p).name == ("ksud.exe" if role == "ksud" else "ksuinit" if role == "init" else module.group(1) + "_kernelsu.ko")
                            or module and PurePosixPath(p).name == module.group(1) + "_kernelsu.ko.gz"]
                require(len(expected) == 1, "Companion Actions artifact layout changed")
                member = expected[0]; data = gunzip(parts[member]) if member.endswith(".gz") else parts[member]
                require(len(data) <= MAX_ASSET, "Expanded module exceeds limit")
                payload = (PurePosixPath(member).name.removesuffix(".gz"), data, None)
                if role: require(role not in files, "Duplicate companion artifact"); files[role] = payload
                else: require(module.group(1) not in modules, "Duplicate KMI artifact"); modules[module.group(1)] = payload
                artifact_ids.append(artifact["id"])
            source = {"repo": repo, "kind": "actions", "runId": selected["id"], "runAttempt": selected.get("run_attempt", 1),
                      "commit": selected["head_sha"], "branch": selected["head_branch"], "managerArtifactId": manager_artifacts[0]["id"], "companionArtifactIds": sorted(artifact_ids), "originPublishedAt": selected.get("created_at")}
            source_id = "a" + str(selected["id"])
            manager_published = selected.get("created_at")
        version, version_code = apk_metadata(files["manager"][1], family)
        mb = self.tool("magiskboot"); files["magiskboot"] = mb[:3]; source["magiskboot"] = mb[3]
        if family == "apatch":
            kp = self.tool("kptools", kpimg_version(files["manager"][1])); files["kptools"] = kp[:3]; source["kernelPatch"] = kp[3]
        if family == "sukisu":
            pin = self.config["sukisuEngine"]
            require(official_url(pin["url"]), "SukiSU engine must be a pinned official KernelSU release")
            files["ksud"] = ("ksud-x86_64-pc-windows-gnu.exe", self.download(pin["url"], pin["sha256"]), pin["url"])
            source["windowsEngine"] = {"repo": "tiann/KernelSU", "url": pin["url"], "sha256": pin["sha256"]}
        if family in ("kernelsu", "sukisu"):
            require("ksud" in files and "init" in files and modules, "Release/run does not provide a complete same-build LKM set")
            for value in [files["init"], *modules.values()]:
                require(len(value[1]) >= 20 and value[1][:6] == b"\x7fELF\x02\x01" and value[1][18:20] == b"\xb7\x00", "Expected arm64 ELF module/init")
        fingerprint = sha(canonical({"source": source, "files": {k: sha(v[1]) for k, v in files.items()}, "modules": {k: sha(v[1]) for k, v in modules.items()}}))
        set_id = f"{family}-{channel}-{source_id}-{fingerprint[:20]}"
        require(isinstance(manager_published, str) and manager_published.endswith("Z")
                and dt.datetime.fromisoformat(manager_published.replace("Z", "+00:00")) <= now() + dt.timedelta(minutes=5), "Invalid upstream manager publication time")
        result = {"id": set_id, "family": family, "version": version, "versionCode": version_code, "channel": channel,
                  "publishedAt": iso(now()), "source": source,
                  "files": {k: self.asset(family, set_id, v[0], v[1], v[2]) for k, v in files.items()},
                  "modules": {k: self.asset(family, set_id, v[0], v[1], v[2]) for k, v in modules.items()}}
        if family == "apatch": result["kpVersion"] = "pending-windows-validation"
        return result


def detect(config, directory, http):
    directory = Path(directory); directory.mkdir(parents=True, exist_ok=True)
    previous, payload = get_previous(config, http, directory)
    detector = Detector(config, directory, http)
    sets = {s["id"]: s for s in payload["sets"]}; old_ids = set(sets)
    failures = []
    for family in REPOS:
        for channel in ("stable", "canary" if family == "magisk" else "dev"):
            try:
                item = detector.discover_one(family, channel)
                if item["id"] not in sets: sets[item["id"]] = item
            except (SyncError, ValueError, KeyError, zipfile.BadZipFile, struct.error) as error:
                message = str(error) if isinstance(error, SyncError) else type(error).__name__
                failures.append({"family": family, "channel": channel, "reason": message})
                print(f"Skipped incomplete {family}/{channel}: {message}")
    new_sets = [s for sid, s in sets.items() if sid not in old_ids]
    require(sets, "No complete resource sets are available; no catalog can be published")
    require(len(payload["sets"]) <= 256, "Previous catalog exceeds client resource-set limit")
    new_paths = {a["cloudPath"] for s in new_sets for a in [*s["files"].values(), *s["modules"].values()]}
    uploads = [a for p, a in detector.uploads.items() if p in new_paths]
    used_hashes = {a["sha256"] for a in uploads}
    for blob in detector.blobs.iterdir():
        if blob.name not in used_hashes: blob.unlink()
    plan = {"schema": 1, "previous": previous, "previousSequence": payload["sequence"],
            "sets": list(sets.values()), "newSetIds": [s["id"] for s in new_sets], "uploads": uploads,
            "createdAt": iso(now()), "renew": not new_sets, "discoveryFailures": failures}
    write_json(directory / "plan.json", plan)
    if not new_sets:
        write_json(directory / "windows-report.json", {"schema": 1, "platform": "windows", "planSha256": sha((directory / "plan.json").read_bytes()),
            "checkedHashes": [], "kpVersions": {}, "acceptedSetIds": [], "rejectedSets": []})
    return plan


def retain_sets(items, per_channel=3, maximum=256):
    """Keep recent complete sets and a latest compatible set for every LKM KMI."""
    def order(item):
        return int(item["versionCode"]), item["publishedAt"], item["id"]
    ordered = sorted(items, key=order, reverse=True)
    mandatory = set(); recent = set(); groups = {}; kmis = set()
    for item in ordered:
        group = item["family"], item["channel"]
        count = groups.get(group, 0); groups[group] = count + 1
        if count == 0: mandatory.add(item["id"])
        if count < per_channel: recent.add(item["id"])
        if item["family"] in ("kernelsu", "sukisu"):
            for kmi in item.get("modules", {}):
                key = item["family"], kmi
                if key not in kmis: mandatory.add(item["id"]); kmis.add(key)
    require(len(mandatory) <= maximum, "More than 256 mandatory family/channel/KMI sets; catalog policy needs review")
    selected = set(mandatory)
    for item in ordered:
        if item["id"] in recent and len(selected) < maximum: selected.add(item["id"])
    return [item for item in ordered if item["id"] in selected]


def check_asset(asset):
    require(isinstance(asset, dict) and component(asset.get("name")) and HEX.fullmatch(asset.get("sha256", ""))
            and type(asset.get("size")) is int and 0 < asset["size"] <= MAX_ASSET, "Invalid planned asset")
    path = asset.get("cloudPath", "")
    require(path.startswith(CLOUD_ROOT + "/") and len(path) <= 1024 and "//" not in path
            and all(component(p) for p in path[len(CLOUD_ROOT) + 1:].split("/"))
            and path.endswith("/" + asset["sha256"] + "/" + asset["name"]), "Invalid immutable cloud path")
    require("officialUrl" not in asset or official_url(asset["officialUrl"]), "Invalid official fallback")


def plan_assets(plan):
    result = {}
    for item in plan["sets"]:
        require(component(item.get("id")) and item.get("family") in REPOS and item.get("source", {}).get("repo") == REPOS[item["family"]], "Invalid resource set identity")
        require(component(item.get("version")) and re.fullmatch(r"\d{1,18}", item.get("versionCode", "")) and item.get("channel") in ("stable", "dev", "canary", "beta"), "Invalid manager version")
        required = {"manager", "magiskboot"}
        if item["family"] in ("kernelsu", "sukisu"): required |= {"ksud", "init"}; require(item.get("modules"), "LKM modules missing")
        if item["family"] == "apatch": required |= {"kptools"}
        require(required <= set(item["files"]) <= {"manager", "magiskboot", "ksud", "init", "kptools"}, "Companion file roles invalid")
        require(all(KMI.fullmatch(k) for k in item.get("modules", {})), "Invalid module KMI")
        for asset in [*item["files"].values(), *item.get("modules", {}).values()]:
            check_asset(asset); result[asset["cloudPath"]] = asset
    require(len(result) <= 32768, "Too many catalog assets")
    return result


def validate_bundle(directory):
    directory = Path(directory); plan = read_json(directory / "plan.json")
    require(plan.get("schema") == 1 and isinstance(plan.get("sets"), list) and len(plan["sets"]) <= 512, "Invalid bundle plan")
    require(len({s["id"] for s in plan["sets"]}) == len(plan["sets"]), "Duplicate set ID")
    assets = plan_assets(plan)
    require(set(plan["newSetIds"]) <= {s["id"] for s in plan["sets"]}, "Unknown new set ID")
    new_paths = {a["cloudPath"] for s in plan["sets"] if s["id"] in plan["newSetIds"] for a in [*s["files"].values(), *s.get("modules", {}).values()]}
    require({a["cloudPath"] for a in plan["uploads"]} == new_paths, "Upload plan is incomplete")
    for asset in plan["uploads"]:
        require(asset == assets[asset["cloudPath"]], "Upload metadata differs from resource set")
        blob = directory / "blobs" / asset["sha256"]
        require(blob.is_file() and not blob.is_symlink(), "Resource blob missing")
        data = blob.read_bytes()
        require(len(data) == asset["size"] and sha(data) == asset["sha256"], "Resource blob integrity failed")
    return plan


def clean_tool_env(directory):
    allowed = {"SYSTEMROOT", "WINDIR", "COMSPEC", "PATH", "PATHEXT", "PROGRAMFILES", "PROGRAMFILES(X86)"}
    env = {k: v for k, v in os.environ.items() if k.upper() in allowed}
    env.update({"TEMP": str(directory), "TMP": str(directory), "HOME": str(directory), "USERPROFILE": str(directory)})
    env.update({"KEEPVERITY": "true", "KEEPFORCEENCRYPT": "true", "PATCHVBMETAFLAG": "false", "MSYS2_ARG_CONV_EXCL": "*"})
    return env


def extract_tool(blob, name, destination, seven_zip):
    destination.mkdir(parents=True, exist_ok=True)
    if name.endswith(".exe"):
        target = destination / name; shutil.copyfile(blob, target); return [target]
    if name.endswith(".zip"):
        with zipfile.ZipFile(blob) as archive:
            members = safe_members(archive)
            require(len(members) <= 512 and sum(i.file_size for i in members) <= 128 * 1024 * 1024
                    and all(i.file_size <= 32 * 1024 * 1024 for i in members), "Windows tool ZIP expansion exceeds limit")
            for info in members:
                target = destination / info.filename; target.parent.mkdir(parents=True, exist_ok=True); target.write_bytes(archive.read(info))
    elif name.endswith(".7z"):
        listing = run([seven_zip, "l", "-slt", blob])
        paths = re.findall(r"^Path = (.+)$", listing, re.M)[1:]
        require(paths and len(paths) <= 512 and len({p.casefold() for p in paths}) == len(paths)
                and all(not PurePosixPath(p.replace("\\", "/")).is_absolute()
                        and all(component(c) for c in PurePosixPath(p.replace("\\", "/")).parts)
                        and not re.match(r"^[A-Za-z]:", p) for p in paths), "Unsafe 7z paths")
        require(not re.search(r"^(Symbolic Link|Hard Link) =", listing, re.M), "Archive links rejected")
        sizes = [int(v) for v in re.findall(r"^Size = (\d+)$", listing, re.M)]
        require(sizes and sum(sizes) <= 128 * 1024 * 1024 and max(sizes) <= 32 * 1024 * 1024, "7z expansion exceeds limit")
        run([seven_zip, "x", "-y", str(blob), "-o" + str(destination)])
    else: raise SyncError("Unsupported Windows tool archive")
    result = list(destination.rglob("*"))
    require(not any(p.is_symlink() for p in result), "Extracted archive contains links")
    return [p for p in result if p.is_file()]


def smoke_patch(item, tools, directory, work, env):
    """Exercise actual patch/re-unpack on a generated v4 init_boot, no device."""
    work.mkdir(parents=True, exist_ok=True)
    magiskboot = tools[item["files"]["magiskboot"]["sha256"]]
    def mb(args, cwd=work, allowed=(0,)):
        return run([magiskboot, *args], cwd=cwd, env=env, allowed=allowed)
    (work / "init").write_bytes(b"root-resource-synthetic-stock-init")
    mb(["cpio", "ramdisk.cpio", "add 0750 init init"])
    ramdisk = (work / "ramdisk.cpio").read_bytes()
    require(ramdisk, "magiskboot did not create a synthetic CPIO")
    header = bytearray(4096); header[:8] = b"ANDROID!"
    struct.pack_into("<I", header, 12, len(ramdisk)); struct.pack_into("<I", header, 20, 1584); struct.pack_into("<I", header, 40, 4)
    image = bytes(header) + ramdisk; image += b"\0" * (-len(image) % 4096)
    original = work / "stock-init-boot.img"; original.write_bytes(image)
    mb(["unpack", original]); mb(["repack", original, work / "roundtrip.img"])
    roundtrip = work / "roundtrip"; roundtrip.mkdir()
    mb(["unpack", work / "roundtrip.img"], roundtrip)
    mb(["cpio", "ramdisk.cpio", "extract init init"], roundtrip)
    require((roundtrip / "init").read_bytes() == (work / "init").read_bytes(), "magiskboot round-trip altered stock init")
    if item["family"] in ("kernelsu", "sukisu"):
        executable = tools[item["files"]["ksud"]["sha256"]]
        init = directory / "blobs" / item["files"]["init"]["sha256"]
        for kmi, module in item["modules"].items():
            target = work / kmi; target.mkdir()
            source = directory / "blobs" / module["sha256"]
            run([executable, "boot-patch", "-b", original, "-m", source, "-i", init,
                 "--kmi", kmi, "--out", target, "--out-name", "patched.img"], cwd=target, env=env)
            patched = target / "patched.img"
            require(patched.is_file() and patched.read_bytes() != image, "LKM synthetic patch was not produced")
            mb(["unpack", patched], target)
            mb(["cpio", "ramdisk.cpio", "extract kernelsu.ko extracted.ko", "extract init extracted.init"], target)
            require(sha((target / "extracted.ko").read_bytes()) == module["sha256"]
                    and sha((target / "extracted.init").read_bytes()) == item["files"]["init"]["sha256"], "LKM patched module/init byte comparison failed")
    elif item["family"] == "magisk":
        with zipfile.ZipFile(directory / "blobs" / item["files"]["manager"]["sha256"]) as apk:
            script = apk.read("assets/boot_patch.sh").decode("utf-8")
            require("overlay.d/sbin/magisk.xz" in script and "overlay.d/sbin/init-ld.xz" in script, "Magisk patch script contract changed")
            for src, name in (("libmagiskinit.so", "magiskinit"), ("libmagisk.so", "magisk"), ("libinit-ld.so", "init-ld")):
                data = apk.read("lib/arm64-v8a/" + src)
                require(len(data) >= 20 and data[:6] == b"\x7fELF\x02\x01" and data[18:20] == b"\xb7\x00", "Magisk arm64 payload changed")
                (work / name).write_bytes(data)
            stub = "overlay.d/sbin/stub.xz" in script
            if stub: (work / "stub.apk").write_bytes(apk.read("assets/stub.apk"))
        shutil.copyfile(work / "ramdisk.cpio", work / "ramdisk.orig")
        for name in ["magisk", "init-ld"] + (["stub.apk"] if stub else []):
            mb(["compress=xz", name, "stub.xz" if name == "stub.apk" else name + ".xz"])
        (work / "config").write_text("KEEPVERITY=true\nKEEPFORCEENCRYPT=true\nRECOVERYMODE=false\nSHA1=" + hashlib.sha1(image).hexdigest() + "\n", encoding="ascii")
        args = ["cpio", "ramdisk.cpio", "add 0750 init magiskinit", "mkdir 0750 overlay.d", "mkdir 0750 overlay.d/sbin",
                "add 0644 overlay.d/sbin/magisk.xz magisk.xz", "add 0644 overlay.d/sbin/init-ld.xz init-ld.xz"]
        if stub: args += ["add 0644 overlay.d/sbin/stub.xz stub.xz"]
        args += ["patch", "backup ramdisk.orig", "mkdir 000 .backup", "add 000 .backup/.magisk config"]
        mb(args)
        # cpio test marks a Magisk ramdisk with exit status 1.
        mb(["cpio", "ramdisk.cpio", "test"], allowed=(1,))
        mb(["repack", original, work / "magisk-patched.img"])
        verify = work / "magisk-verify"; verify.mkdir(); mb(["unpack", work / "magisk-patched.img"], verify)
        mb(["cpio", "ramdisk.cpio", "test"], verify, (1,))


def verify_windows(directory, seven_zip="7z", apk_signer=None):
    require(os.name == "nt", "Windows verification must run on native Windows")
    directory = Path(directory).resolve(); plan = validate_bundle(directory)
    work = directory / "windows-check"; work.mkdir(exist_ok=True)
    env = clean_tool_env(work); checked = set(); kp_versions = {}; tools = {}; accepted = []; rejected = []
    def verify_set(item):
        set_checked = set()
        for role, asset in item["files"].items():
            blob = directory / "blobs" / asset["sha256"]
            if role == "manager":
                apk_metadata(blob.read_bytes(), item["family"])
                require(apk_signer, "Android apksigner.jar is required for APK signature validation")
                run(["java", "-jar", apk_signer, "verify", "--verbose", blob], env=env)
            elif role in ("magiskboot", "ksud", "kptools") and asset["sha256"] not in tools:
                paths = extract_tool(blob, asset["name"], work / asset["sha256"], seven_zip)
                expected = "magiskboot.exe" if role == "magiskboot" else "win/kptools.exe" if role == "kptools" else asset["name"]
                matches = [p for p in paths if p.relative_to(work / asset["sha256"]).as_posix() == expected]
                require(len(matches) == 1, "Windows archive executable layout changed")
                executable = matches[0]
                require(executable.read_bytes()[:2] == b"MZ", "Windows tool is not a PE executable")
                if role == "magiskboot":
                    output = run([executable], cwd=executable.parent, env=env, allowed=(0, 1))
                    require(all(word in output.lower() for word in ("unpack", "repack", "cpio")), "magiskboot CLI contract changed")
                elif role == "ksud":
                    run([executable, "--version"], cwd=executable.parent, env=env)
                    output = run([executable, "boot-patch", "--help"], cwd=executable.parent, env=env)
                    require(all(word in output for word in ("--boot", "--module", "--init", "--kmi", "--out", "--out-name")), "ksud boot-patch CLI contract changed")
                else:
                    version = run([executable, "-v"], cwd=executable.parent, env=env)
                    require(component(version), "Invalid kptools version output")
                tools[asset["sha256"]] = executable
            set_checked.add(asset["sha256"])
        if item["family"] == "apatch":
            apk = directory / "blobs" / item["files"]["manager"]["sha256"]
            with zipfile.ZipFile(apk) as archive: kpimg = archive.read("assets/kpimg")
            target = work / (item["id"] + "-kpimg"); target.write_bytes(kpimg)
            executable = tools[item["files"]["kptools"]["sha256"]]
            version = run([executable, "-v"], cwd=executable.parent, env=env)
            embedded = run([executable, "-v", "-k", target], cwd=executable.parent, env=env)
            require(version == embedded and component(version), "APatch kpimg / Windows KernelPatch version mismatch")
            kp_versions[item["id"]] = version
        for asset in item.get("modules", {}).values(): set_checked.add(asset["sha256"])
        smoke_patch(item, tools, directory, work / item["id"], env)
        return set_checked
    for item in plan["sets"]:
        if item["id"] not in plan["newSetIds"]: continue
        try:
            checked.update(verify_set(item)); accepted.append(item["id"])
        except (SyncError, ValueError, zipfile.BadZipFile, OSError) as error:
            message = str(error) if isinstance(error, SyncError) else type(error).__name__
            rejected.append({"id": item["id"], "reason": message})
            kp_versions.pop(item["id"], None)
            print(f"Rejected incomplete Windows resource set {item['id']}: {message}")
    report = {"schema": 1, "planSha256": sha((directory / "plan.json").read_bytes()),
              "checkedHashes": sorted(checked), "kpVersions": kp_versions, "platform": "windows",
              "acceptedSetIds": accepted, "rejectedSets": rejected}
    write_json(directory / "windows-report.json", report)
    return report


class OpenList:
    def __init__(self, base, token="", http=None):
        self.base, self.token, self.http = base.rstrip("/"), token, http or Http()

    def call(self, api, body, allow_failure=False):
        data = self.http.get_json(self.base + "/api/" + api, data=canonical(body), method="POST",
                                  headers={"Authorization": self.token, "Content-Type": "application/json"})
        require(isinstance(data, dict) and type(data.get("code")) is int, "OpenList response schema changed")
        if not allow_failure: require(data["code"] == 200, f"OpenList {api} failed ({data['code']}); credentials/permissions may need refresh")
        return data

    def direct_url(self, path):
        result = self.call("fs/get", {"path": path, "password": ""})
        url = result.get("data", {}).get("raw_url", ""); p = urllib.parse.urlsplit(url)
        require(p.scheme == "https" and p.hostname and not p.username and not p.password
                and p.hostname != urllib.parse.urlsplit(self.base).hostname, "OpenList returned a proxy/insecure link; large files may not traverse the remote server")
        headers = {}
        for name, value in result.get("data", {}).get("header", {}).items():
            if name.lower() != "user-agent": continue
            if isinstance(value, list): value = value[0] if len(value) == 1 else ""
            require(isinstance(value, str) and 0 < len(value) <= 2048 and not re.search(r"[\x00-\x1f\x7f]", value), "Invalid direct-link header")
            headers["User-Agent" if name.lower() == "user-agent" else "Referer"] = value
        return url, headers

    def verify_remote(self, asset):
        parent = str(PurePosixPath(asset["cloudPath"]).parent)
        self.call("fs/list", {"path": parent, "password": "", "page": 1, "per_page": 100, "refresh": True})
        # raw_url lives only in this stack; never save or log signed CDN URLs.
        url, headers = self.direct_url(asset["cloudPath"])
        content = self.http.request(url, headers=headers)
        require(len(content) == asset["size"] and sha(content) == asset["sha256"], "Cloud round-trip hash/byte-size mismatch; catalog unchanged")

    def mkdirs(self, path, mount):
        require(path.startswith(mount + "/"), "Upload path is outside local mount")
        current = mount
        for part in path[len(mount) + 1:].split("/"):
            current += "/" + part
            result = self.call("fs/get", {"path": current, "password": ""}, allow_failure=True)
            if result["code"] == 200:
                require(result.get("data", {}).get("is_dir") is True, "Upload folder collides with a file")
            else:
                require(result["code"] == 500 and any(x in result.get("message", "").lower() for x in ("not found", "not exist", "failed get parent")), "OpenList folder lookup failed")
                self.call("fs/mkdir", {"path": current})

    def upload(self, asset, blob, mount):
        check_asset(asset)
        parent = str(PurePosixPath(asset["cloudPath"]).parent)
        self.mkdirs(parent, mount)
        existing = self.call("fs/get", {"path": asset["cloudPath"], "password": ""}, allow_failure=True)
        if existing["code"] == 200:
            self.verify_remote(asset)
            return
        require(existing["code"] == 500 and any(x in existing.get("message", "").lower() for x in ("not found", "not exist")), "Cannot establish immutable upload path absence")
        # This HTTP PUT is only to the loopback runner instance, never Debian.
        p = urllib.parse.urlsplit(self.base)
        require(p.scheme == "http" and p.hostname == "127.0.0.1", "Uploads require a local loopback OpenList")
        with Path(blob).open("rb") as stream:
            data = self.http.get_json(self.base + "/api/fs/put", data=stream, method="PUT", headers={
                "Authorization": self.token, "File-Path": urllib.parse.quote(asset["cloudPath"], safe=""),
                "Content-Length": str(asset["size"]), "Content-Type": "application/octet-stream", "As-Task": "false"})
        require(data.get("code") == 200, "Loopback direct upload failed; no catalog publication")


@contextlib.contextmanager
def local_openlist(config, directory, http):
    require(sys.platform.startswith("linux"), "Publishing requires Linux runner")
    version = config.get("openlistVersion"); require(version == "v4.2.9", "Only audited OpenList v4.2.9 is allowed")
    release = http.github("/repos/OpenListTeam/OpenList/releases/tags/" + version)
    matches = [a for a in release.get("assets", []) if a["name"] == config["openlistAsset"]]
    require(len(matches) == 1, "Pinned OpenList Linux asset not found")
    asset = matches[0]; digest = config.get("openlistSha256") or (asset.get("digest") or "").removeprefix("sha256:")
    require(HEX.fullmatch(digest or ""), "OpenList has no official asset digest; pin reviewed openlistSha256 before executing")
    data = http.request(asset["browser_download_url"])
    require(sha(data) == digest, "OpenList binary archive digest mismatch")
    directory = Path(directory); directory.mkdir(parents=True, exist_ok=True); os.chmod(directory, 0o700)
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
        members = [m for m in archive.getmembers() if m.isfile() and PurePosixPath(m.name).name == "openlist"]
        require(len(members) == 1 and members[0].size <= MAX_ASSET, "OpenList tar archive layout changed")
        binary = directory / "openlist"; binary.write_bytes(archive.extractfile(members[0]).read()); os.chmod(binary, 0o700)
    with socket.socket() as sock: sock.bind(("127.0.0.1", 0)); port = sock.getsockname()[1]
    data_dir = directory / "data"; data_dir.mkdir(mode=0o700)
    settings = {"force": True, "scheme": {"address": "127.0.0.1", "http_port": port, "https_port": -1,
                "force_https": False}, "log": {"enable": False}, "temp_dir": str(directory / "upload-temp")}
    write_json(data_dir / "config.json", settings)
    password = secrets.token_urlsafe(32)
    # CLI prints its password. Capture and discard it; never forward stdout.
    run([binary, "admin", "set", password, "--data", data_dir], cwd=directory)
    process = subprocess.Popen([str(binary), "server", "--data", str(data_dir)], cwd=directory,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    client = OpenList(f"http://127.0.0.1:{port}")
    try:
        for _ in range(60):
            require(process.poll() is None, "Temporary OpenList failed to start")
            try:
                response = client.call("auth/login", {"username": "admin", "password": password})
                client.token = response["data"]["token"]; break
            except SyncError: time.sleep(0.5)
        else: raise SyncError("Temporary OpenList login timeout")
        mount = CLOUD_ROOT.rsplit("/", 1)[0]
        addition = {"root_folder_id": secret("ILANZOU_ROOT_FOLDER_ID"),
                    "username": secret("ILANZOU_USERNAME"), "password": secret("ILANZOU_PASSWORD"),
                    "Token": os.environ.get("ILANZOU_TOKEN", ""), "UUID": os.environ.get("ILANZOU_UUID", ""), "ip": os.environ.get("ILANZOU_IP", "")}
        require(addition["root_folder_id"].isdigit(), "ILanZou folder ID must be numeric")
        client.call("admin/storage/create", {"mount_path": mount, "driver": "ILanZou", "addition": canonical(addition).decode(),
                    "cache_expiration": 0, "order": 0, "remark": "ephemeral-root-resource-sync", "disabled": False,
                    "web_proxy": False, "webdav_policy": "302_redirect", "enable_sign": False})
        yield client, mount
    finally:
        process.terminate()
        try: process.wait(timeout=15)
        except subprocess.TimeoutExpired: process.kill(); process.wait()
        shutil.rmtree(directory)


def secret(name):
    value = os.environ.get(name, "")
    require(value and "\x00" not in value, "Required environment secret missing: " + name)
    return value


def sign_payload(payload, key_id, private_key, directory):
    require(component(key_id), "Invalid signing key ID")
    directory = Path(directory); data = canonical(payload)
    require(len(data) <= MAX_CATALOG * 3 // 4, "Catalog payload exceeds signed-envelope limit")
    target = directory / "payload-to-sign.json"; signature = directory / "signature.bin"
    target.write_bytes(data)
    run(["openssl", "dgst", "-sha256", "-sign", private_key, "-out", signature, target])
    sig = signature.read_bytes(); require(len(sig) == 384, "Private signing key must be RSA-3072")
    return {"algorithm": "RS256", "keyId": key_id, "payload": b64(data), "signature": b64(sig)}


def deploy_catalog(config, envelope, directory, expected_previous=None):
    ssh = config["ssh"]
    require(re.fullmatch(r"[a-zA-Z0-9.-]+", ssh["host"]) and re.fullmatch(r"[a-z_][a-z0-9_-]*", ssh["user"]), "Invalid SSH host/user")
    require(type(ssh["port"]) is int and 0 < ssh["port"] <= 65535, "Invalid SSH port")
    remote_dir = ssh["directory"]
    require(re.fullmatch(r"/[a-zA-Z0-9/_-]+", remote_dir) and ".." not in remote_dir.split("/"), "SSH target must be an absolute safe ASCII directory")
    directory = Path(directory); local = directory / "catalog-v1.json"; local.write_bytes(canonical(envelope))
    require(local.stat().st_size <= MAX_CATALOG, "Signed catalog exceeds size limit")
    key = directory / "ssh-key"; hosts = directory / "known-hosts"
    key.write_text(secret("DEPLOY_SSH_KEY") + "\n", encoding="utf-8"); hosts.write_text(secret("DEPLOY_KNOWN_HOSTS") + "\n", encoding="utf-8")
    os.chmod(key, 0o600); os.chmod(hosts, 0o600)
    common = ["-i", str(key), "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes", "-o", "UserKnownHostsFile=" + str(hosts), "-o", "IdentitiesOnly=yes"]
    target = ssh["user"] + "@" + ssh["host"]
    stage = remote_dir + "/catalog-v1.json.upload-" + sha(local.read_bytes())[:20]
    expected = sha(canonical(expected_previous)) if expected_previous is not None else "absent"
    script = """import os,sys,hashlib,json,fcntl
root,stage,digest,expected=sys.argv[1:]
assert os.path.realpath(root)==root and os.path.dirname(stage)==root
assert not os.path.islink(stage)
with open(root+'/.catalog-publish.lock','a') as lock:
 fcntl.flock(lock,fcntl.LOCK_EX)
 target=root+'/catalog-v1.json'
 assert not os.path.islink(target)
 if expected=='absent':
  assert not os.path.exists(target),'bootstrap catalog already exists'
 else:
  with open(target,'rb') as old: previous=old.read(2097153)
  assert len(previous)<=2097152
  canonical=json.dumps(json.loads(previous),ensure_ascii=False,sort_keys=True,separators=(',',':'),allow_nan=False).encode('utf-8')
  assert hashlib.sha256(canonical).hexdigest()==expected,'catalog changed; rerun discovery'
 with open(stage,'rb') as pending: data=pending.read(2097153)
 assert len(data)<=2097152 and hashlib.sha256(data).hexdigest()==digest
 os.chmod(stage,0o644)
 with open(stage,'rb') as pending: os.fsync(pending.fileno())
 os.replace(stage,target)
 d=os.open(root,os.O_RDONLY); os.fsync(d); os.close(d)
"""
    try:
        run(["scp", *common, "-P", ssh["port"], local, target + ":" + stage])
        remote = " ".join(shlex.quote(x) for x in ["python3", "-c", script, remote_dir, stage, sha(local.read_bytes()), expected])
        run(["ssh", *common, "-p", ssh["port"], target, remote])
    finally:
        key.unlink(missing_ok=True); hosts.unlink(missing_ok=True)


def publish(config, directory, http):
    directory = Path(directory).resolve(); plan = validate_bundle(directory)
    report = read_json(directory / "windows-report.json")
    require(report.get("schema") == 1 and report.get("platform") == "windows" and report.get("planSha256") == sha((directory / "plan.json").read_bytes()), "Windows verification report does not match plan")
    previous, current = get_previous(config, http, directory)
    require(current["sequence"] == plan["previousSequence"] and previous == plan["previous"], "Catalog changed during run; rerun discovery")
    old = {s["id"]: s for s in current["sets"]}
    planned = {s["id"]: s for s in plan["sets"]}
    require(set(old) <= set(planned) and all(planned[k] == v for k, v in old.items()), "Publication would modify/drop historical resource sets")
    require(set(plan["newSetIds"]) == set(planned) - set(old), "New set identity mismatch")
    accepted = set(report.get("acceptedSetIds", []))
    rejected = {x["id"] for x in report.get("rejectedSets", [])}
    require(not accepted & rejected and accepted | rejected == set(plan["newSetIds"]), "Windows candidate decisions are incomplete")
    plan["sets"] = [s for s in plan["sets"] if s["id"] in old or s["id"] in accepted]
    require(plan["sets"], "All initial candidates failed Windows validation; catalog remains unpublished")
    plan["newSetIds"] = sorted(accepted)
    accepted_paths = {a["cloudPath"] for s in plan["sets"] if s["id"] in accepted for a in [*s["files"].values(), *s.get("modules", {}).values()]}
    plan["uploads"] = [a for a in plan["uploads"] if a["cloudPath"] in accepted_paths]
    require(set(report.get("checkedHashes", [])) == {a["sha256"] for a in plan["uploads"]}, "Windows verification did not cover all accepted hashes")
    for item in plan["sets"]:
        if item["family"] == "apatch" and item["id"] in plan["newSetIds"]:
            version = report.get("kpVersions", {}).get(item["id"], "")
            require(component(version), "Windows did not verify APatch kpimg")
            item["kpVersion"] = version
    plan_assets(plan)
    plan["sets"] = retain_sets(plan["sets"])
    retained_paths = {a["cloudPath"] for s in plan["sets"] for a in [*s["files"].values(), *s.get("modules", {}).values()]}
    plan["uploads"] = [a for a in plan["uploads"] if a["cloudPath"] in retained_paths]
    remote = OpenList(config["openlistUrl"], os.environ.get("REMOTE_OPENLIST_TOKEN", ""))
    if plan["uploads"]:
        with local_openlist(config, directory / "private-openlist", http) as (local, mount):
            for asset in plan["uploads"]:
                local.upload(asset, directory / "blobs" / asset["sha256"], mount)
                # Remote list must see upload, and its HTTPS direct bytes must match.
                for attempt in range(5):
                    try: remote.verify_remote(asset); break
                    except SyncError:
                        if attempt == 4: raise
                        time.sleep(2 ** attempt)
    published = now(); days = config.get("expireDays", 7)
    require(type(days) is int and 1 <= days <= 30, "expireDays must be 1..30")
    sequence = max(int(time.time() * 1000), current["sequence"] + 1)
    require(sequence < 2 ** 53, "Catalog sequence exceeds safe integer range")
    payload = {"schema": 1, "sequence": sequence, "publishedAt": iso(published), "expiresAt": iso(published + dt.timedelta(days=days)), "sets": plan["sets"]}
    private_key = directory / "private-signing.pem"
    private_key.write_text(secret("CATALOG_SIGNING_KEY") + "\n", encoding="ascii"); os.chmod(private_key, 0o600)
    try:
        envelope = sign_payload(payload, config["keyId"], private_key, directory)
        verify_envelope(envelope, read_json(config["trustFile"]), directory)
        deploy_catalog(config, envelope, directory, previous)
        # Compare bytes from the public catalog path before declaring publication.
        served = http.get_json(config["catalogUrl"])
        require(served == envelope, "Server catalog read-back mismatch; inspect deployment before retrying")
    finally: private_key.unlink(missing_ok=True)
    return envelope


def keygen(directory, key_id):
    require(component(key_id), "Invalid key ID")
    directory = Path(directory).resolve(); require(not directory.exists(), "Key output directory already exists")
    directory.mkdir(parents=True, mode=0o700)
    private = directory / "catalog-private.pem"
    run(["openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:3072", "-out", private]); os.chmod(private, 0o600)
    output = run(["openssl", "rsa", "-in", private, "-noout", "-modulus"])
    match = re.search(r"Modulus=([A-Fa-f0-9]+)", output); require(match, "Cannot export RSA modulus")
    key = {"id": key_id, "modulus": b64(bytes.fromhex(match.group(1))), "exponent": b64((65537).to_bytes(3, "big"))}
    write_json(directory / "trust.json", {"keys": [key]})
    return directory


def load_config(path):
    path = Path(path).resolve(); config = read_json(path)
    require(config.get("cloudRoot", CLOUD_ROOT) == CLOUD_ROOT, "cloudRoot must match the application catalog contract")
    trust = Path(config["trustFile"]); config["trustFile"] = str(trust if trust.is_absolute() else path.parent / trust)
    for field in ("catalogUrl", "openlistUrl"):
        parsed = urllib.parse.urlsplit(config[field])
        require(parsed.scheme in ("http", "https") and parsed.hostname and not parsed.username and not parsed.password and not parsed.fragment, "Invalid public server URL")
    return config


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("detect", "verify-windows", "publish", "keygen"))
    parser.add_argument("--config", default="config.json")
    parser.add_argument("--work", required=True, help="Dedicated private run directory")
    parser.add_argument("--key-id", default="root-resources-2026")
    parser.add_argument("--seven-zip", default="7z")
    parser.add_argument("--apk-signer")
    args = parser.parse_args(argv)
    if args.command == "keygen":
        keygen(args.work, args.key_id); print("RSA-3072 keypair created; keep catalog-private.pem private")
        return
    if args.command == "verify-windows":
        signer = args.apk_signer
        if not signer:
            root = Path(os.environ.get("ANDROID_HOME", os.environ.get("ANDROID_SDK_ROOT", ""))) / "build-tools"
            choices = sorted(root.glob("*/lib/apksigner.jar"))
            signer = str(choices[-1]) if choices else None
        verify_windows(args.work, args.seven_zip, signer); print("New resource hashes passed Windows validation")
        return
    config = load_config(args.config)
    http = Http(os.environ.get("UPSTREAM_READ_TOKEN", ""))
    if args.command == "detect":
        plan = detect(config, args.work, http)
        print(f"Discovered {len(plan['newSetIds'])} new complete resource sets; retaining history")
        if os.environ.get("GITHUB_OUTPUT"):
            with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
                output.write("needsWindows=" + ("true" if plan["newSetIds"] else "false") + "\n")
    else:
        envelope = publish(config, args.work, http)
        print("Published signed catalog sequence " + str(json.loads(unb64(envelope["payload"]))["sequence"]))


if __name__ == "__main__":
    try: main()
    except (SyncError, ValueError, KeyError, struct.error, zipfile.BadZipFile, tarfile.TarError) as error:
        # Do not expose raw HTTP bodies, environment values, or signed raw_url.
        print("Root resource synchronization failed: " + (str(error) if isinstance(error, SyncError) else type(error).__name__), file=sys.stderr)
        sys.exit(1)
