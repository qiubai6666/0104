#!/usr/bin/env python3
"""Single-host release synchronization. Python 3.11+, OpenSSL; no upstream code execution."""
from __future__ import annotations

import argparse
import base64
import contextlib
import datetime as dt
import gzip
import hashlib
import http.client
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import secrets
import tempfile
import stat
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

MAX_ASSET = 128 * 1024 * 1024
MAX_CATALOG = 2 * 1024 * 1024
MAX_JSON = 8 * 1024 * 1024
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


def sign_payload(payload, key_id, private_key, directory):
    require(component(key_id), "Invalid signing key ID")
    private_key = Path(private_key)
    require(private_key.is_file() and not private_key.is_symlink(), "Signing key is missing or linked; run init first")
    data = canonical(payload); directory = Path(directory)
    require(len(data) <= MAX_CATALOG * 3 // 4, "Catalog payload exceeds signed-envelope limit")
    target, signature = directory / "payload-to-sign.json", directory / "signature.bin"
    target.write_bytes(data)
    run(["openssl", "dgst", "-sha256", "-sign", private_key, "-out", signature, target])
    value = signature.read_bytes(); require(len(value) == 384, "Private signing key must be RSA-3072")
    return {"algorithm": "RS256", "keyId": key_id, "payload": b64(data), "signature": b64(value)}


def safe_members(archive, *, apk=False):
    total = 0; seen = set()
    require(len(archive.infolist()) <= 4096, "ZIP member count exceeds limit")
    for info in archive.infolist():
        path = PurePosixPath(info.filename)
        require(info.filename == info.orig_filename and not path.is_absolute() and ".." not in path.parts and "\\" not in info.orig_filename
                and not re.match(r"^[A-Za-z]:", info.filename)
                and not stat.S_ISLNK(info.external_attr >> 16) and not info.flag_bits & 1
                and info.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED), "Unsafe/unsupported ZIP member")
        # Android resources are case-sensitive; legal res/a.xml + res/A.xml must
        # not be rejected. Only selected patch members are ever read from APKs.
        normalized = str(path) if apk else str(path).casefold()
        safe_parts = all(component(p) for p in path.parts) if not apk else all(
            p not in ("", ".", "..") and not re.search(r"[\x00-\x1f\x7f]", p) for p in info.filename.rstrip("/").split("/"))
        require(normalized not in seen and safe_parts, "Duplicate/unsafe ZIP member name")
        seen.add(normalized)
        total += info.file_size
        require(info.file_size <= MAX_ASSET and total <= 512 * 1024 * 1024, "ZIP expansion exceeds limit")
    return [i for i in archive.infolist() if not i.is_dir()]


def gunzip(data):
    try:
        with gzip.GzipFile(fileobj=io.BytesIO(data)) as stream:
            expanded = stream.read(MAX_ASSET + 1)
    except (OSError, EOFError):
        raise SyncError("Invalid compressed kernel module") from None
    require(len(expanded) <= MAX_ASSET, "Expanded module exceeds limit")
    return expanded


def choose_apk(names):
    names = [n for n in names if n.lower().endswith(".apk") and not re.search(r"(?i)debug|spoof|obfus", n)]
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
        try: root = ET.fromstring(data)
        except ET.ParseError: raise SyncError("APK manifest XML is invalid") from None
        ns = "{http://schemas.android.com/apk/res/android}"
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
        names = [i.filename for i in safe_members(apk, apk=True)]
        require(apk.testzip() is None, "APK CRC validation failed")
        require("AndroidManifest.xml" in names, "APK manifest missing")
        version, code = axml_version(apk.read("AndroidManifest.xml"))
        require(component(version) and re.fullmatch(r"\d{1,18}", code), "APK version is unresolved; upstream layout changed")
        if family == "apatch":
            require("assets/kpimg" in names and apk.getinfo("assets/kpimg").file_size > 0, "APatch APK is missing kpimg")
        elif family == "magisk":
            require(all(n in names for n in ("assets/boot_patch.sh", "assets/stub.apk", "lib/arm64-v8a/libmagiskinit.so", "lib/arm64-v8a/libmagisk.so", "lib/arm64-v8a/libinit-ld.so")), "Magisk APK patch payload changed")
            script = apk.read("assets/boot_patch.sh")
            require(all(token in script for token in (b"overlay.d/sbin/magisk.xz", b"overlay.d/sbin/init-ld.xz")),
                    "Magisk boot patch format is unsupported by the pinned engine")
            for name in ("libmagiskinit.so", "libmagisk.so", "libinit-ld.so"):
                validate_elf(apk.read("lib/arm64-v8a/" + name))
        return version, code


def kpimg_version(apk_data):
    # KernelPatch kernel/include/preset.h: magic[8], version{_,patch,minor,major}.
    # The Windows client independently confirms this with kptools before patching.
    with zipfile.ZipFile(io.BytesIO(apk_data)) as archive:
        data = archive.read("assets/kpimg")
    require(len(data) >= 64 and data[:8] == b"KP1158\0\0", "Unknown KernelPatch preset header; do not guess a tool version")
    patch, minor, major = data[9:12]
    require((major, minor, patch) != (0, 0, 0), "Invalid KernelPatch preset version")
    return f"{major}.{minor}.{patch}"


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


# Windows engines deliberately stay on versions already exercised by the app.
# Release managers/modules change independently; this process never executes them.
PINNED_TOOLS = {
    "magiskboot": {
        "name": "magiskboot-e159716-release-windows-mingw-w64-ucrt-x86_64-standalone.zip",
        "url": "https://github.com/PinNaCode/magiskboot_build/releases/download/last-ci/magiskboot-e159716-release-windows-mingw-w64-ucrt-x86_64-standalone.zip",
        "sha256": "c46497e35823cf1336a0b3b3b224fd7e08b084476544ba8a8c2515b9de664808"},
    "ksud": {
        "name": "ksud-x86_64-pc-windows-gnu.exe",
        "url": "https://github.com/tiann/KernelSU/releases/download/v3.3.1/ksud-x86_64-pc-windows-gnu.exe",
        "sha256": "c259b0111a4fc6ab21f0f1a6d56b66cf87b377e3f87325340c8221fff904b88f"},
    "kptools": {
        "name": "kptools-msys2-win.7z",
        "url": "https://github.com/bmax121/KernelPatch/releases/download/0.13.9/kptools-msys2-win.7z",
        "sha256": "a65fbd0acb34a2e1e775184a50275437496669ce48cd1541b954d9336a194bd6"}}


class SafeRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        parsed = urllib.parse.urlsplit(newurl)
        require(parsed.scheme == "https" and parsed.hostname and not parsed.username and not parsed.password,
                "Rejected insecure HTTP redirect")
        redirected = super().redirect_request(req, fp, code, msg, headers, newurl)
        if redirected and parsed.netloc != urllib.parse.urlsplit(req.full_url).netloc:
            redirected.remove_header("Authorization")
        return redirected


class Http:
    """Bounded streaming I/O; errors never include URLs, bodies or credentials."""
    def __init__(self, token="", api="https://api.github.com", timeout=60):
        self.token, self.api, self.timeout = token, api.rstrip("/"), timeout
        self.opener = urllib.request.build_opener(SafeRedirect())

    def headers(self, url, extra):
        result = {"User-Agent": "OrangeTools-root-resource-sync/2", "Accept-Encoding": "identity"}
        result.update(extra or {})
        if self.token and urllib.parse.urlsplit(url).netloc == urllib.parse.urlsplit(self.api).netloc:
            result["Authorization"] = "Bearer " + self.token
        return result

    def request(self, url, *, data=None, method=None, headers=None, limit=MAX_JSON):
        attempts = 1 if method in ("PUT", "POST") else 3
        for attempt in range(attempts):
            try:
                req = urllib.request.Request(url, data=data, method=method, headers=self.headers(url, headers))
                with self.opener.open(req, timeout=self.timeout) as response:
                    blocks, amount = [], 0
                    while chunk := response.read(min(65536, limit + 1 - amount)):
                        amount += len(chunk)
                        require(amount <= limit, "HTTP response exceeds configured limit")
                        blocks.append(chunk)
                    return b"".join(blocks)
            except urllib.error.HTTPError as error:
                code = error.code; error.close()
                if code in (429, 500, 502, 503, 504) and attempt + 1 < attempts:
                    time.sleep(2 ** attempt); continue
                raise SyncError(f"HTTP request failed ({code}); check permissions/rate limits") from None
            except (urllib.error.URLError, TimeoutError, OSError):
                if attempt + 1 < attempts:
                    time.sleep(2 ** attempt); continue
                raise SyncError("HTTP transport failed") from None

    def get_json(self, url, **kw):
        try:
            return json.loads(self.request(url, **kw))
        except (ValueError, UnicodeError):
            raise SyncError("Server returned invalid JSON") from None

    def github(self, path):
        return self.get_json(self.api + path, headers={"Accept": "application/vnd.github+json",
                            "X-GitHub-Api-Version": "2022-11-28"})

    def stream(self, url, target, *, headers=None, limit=MAX_ASSET, blocked_hosts=()):
        target = Path(target); part = target.with_name(target.name + ".part")
        target.parent.mkdir(parents=True, exist_ok=True)
        for attempt in range(3):
            try:
                request = urllib.request.Request(url, headers=self.headers(url, headers))
                with self.opener.open(request, timeout=self.timeout) as response:
                    parsed = urllib.parse.urlsplit(response.geturl())
                    require(not blocked_hosts or parsed.scheme == "https" and parsed.hostname not in blocked_hosts,
                            "Download redirects through the OpenList server or insecure transport")
                    length = response.headers.get("Content-Length")
                    require(length is None or length.isdecimal() and 0 < int(length) <= limit,
                            "Download Content-Length exceeds limit or is invalid")
                    digest = hashlib.sha256(); amount = 0
                    with part.open("wb") as output:
                        while chunk := response.read(65536):
                            amount += len(chunk)
                            require(amount <= limit, "Downloaded asset exceeds limit")
                            digest.update(chunk); output.write(chunk)
                        output.flush(); os.fsync(output.fileno())
                    if amount == 0 or length is not None and amount != int(length):
                        raise EOFError("Truncated/empty download")
                    metadata = {"sha256": digest.hexdigest(), "size": amount,
                                "etag": response.headers.get("ETag", ""),
                                "lastModified": response.headers.get("Last-Modified", "")}
                os.replace(part, target)
                return metadata
            except urllib.error.HTTPError as error:
                code = error.code; error.close()
                if code == 304:
                    return {"notModified": True}
                if code in (429, 500, 502, 503, 504) and attempt < 2:
                    time.sleep(2 ** attempt); continue
                raise SyncError(f"Asset download failed ({code})") from None
            except (urllib.error.URLError, TimeoutError, OSError, EOFError, http.client.HTTPException):
                if attempt < 2:
                    time.sleep(2 ** attempt); continue
                raise SyncError("Asset transport failed") from None
            finally:
                part.unlink(missing_ok=True)


def file_sha(path, algorithm="sha256"):
    digest = hashlib.new(algorithm)
    with Path(path).open("rb") as stream:
        while chunk := stream.read(65536): digest.update(chunk)
    return digest.hexdigest()


def atomic_json(path, value, *, mode=0o644):
    path = Path(path); path.parent.mkdir(parents=True, exist_ok=True)
    require(not path.is_symlink() and not path.parent.is_symlink(), "Linked output path refused")
    temporary = path.with_name(path.name + ".new-" + secrets.token_hex(6))
    try:
        with temporary.open("xb") as stream:
            os.chmod(temporary, mode); stream.write(canonical(value)); stream.flush(); os.fsync(stream.fileno())
        os.replace(temporary, path)
        if os.name != "nt":
            descriptor = os.open(path.parent, os.O_RDONLY)
            try: os.fsync(descriptor)
            finally: os.close(descriptor)
    finally:
        temporary.unlink(missing_ok=True)


@contextlib.contextmanager
def single_lock(directory):
    directory = Path(directory); directory.mkdir(parents=True, exist_ok=True)
    with (directory / "sync.lock").open("a+b") as lock:
        try:
            if os.name == "nt":
                import msvcrt
                if lock.tell() == 0: lock.write(b"0"); lock.flush()
                lock.seek(0); msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise SyncError("Another synchronization is running") from None
        try: yield
        finally:
            if os.name == "nt":
                lock.seek(0); msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
            else: fcntl.flock(lock.fileno(), fcntl.LOCK_UN)


def validate_elf(data, *, module_kmi=None):
    require(len(data) >= 64 and data[:6] == b"\x7fELF\x02\x01" and data[18:20] == b"\xb7\x00",
            "Expected ARM64 ELF module/init")
    kind = struct.unpack_from("<H", data, 16)[0]
    require(kind == 1 if module_kmi else kind in (2, 3), "Unexpected ELF module/init type")
    if module_kmi:
        match = re.search(rb"vermagic=(\d{1,2}\.\d{1,2})([^\x00\r\n]{0,512})\x00", data)
        expected_android, expected_kernel = module_kmi.split("-")
        require(match and match[1].decode() == expected_kernel, "Module vermagic kernel does not match its KMI filename")
        # Official modules can omit the Android generation in vermagic. The
        # same-release asset name remains the KMI source in that case.
        android = re.search(rb"(?:^|[-_])android(\d{1,2})(?:[-_\s]|$)", match[2])
        require(not android or "android" + android[1].decode() == expected_android,
                "Module vermagic Android generation does not match its KMI filename")


class Detector:
    def __init__(self, config, directory, http):
        self.config, self.directory, self.http = config, Path(directory), http
        self.blobs = self.directory / "blobs"; self.blobs.mkdir(parents=True, exist_ok=True)
        self.upstream = self.directory / "upstream"; self.upstream.mkdir(parents=True, exist_ok=True)
        self.raw_cache = {}

    def download(self, url, digest=None):
        require(official_url(url), "Upstream URL is not an official release asset")
        require(digest is None or HEX.fullmatch(digest), "Invalid upstream digest")
        if url in self.raw_cache:
            path, expected = self.raw_cache[url]; data = path.read_bytes()
            require(sha(data) == expected and (digest is None or expected == digest), "Upstream digest changed within one sync")
            return data
        if digest:
            known = self.blobs / digest
            if known.is_file() and not known.is_symlink() and known.stat().st_size <= MAX_ASSET and file_sha(known) == digest:
                data = known.read_bytes(); self.raw_cache[url] = (known, digest); return data
        target = self.upstream / sha(url.encode()); meta_path = target.with_suffix(".json")
        try: metadata = read_json(meta_path) if meta_path.is_file() else {}
        except (OSError, ValueError): metadata = {}
        if not isinstance(metadata, dict): metadata = {}
        cache_ok = (target.is_file() and not target.is_symlink() and 0 < target.stat().st_size <= MAX_ASSET
                    and file_sha(target) == metadata.get("sha256"))
        headers = {}
        if cache_ok:
            if metadata.get("etag"): headers["If-None-Match"] = metadata["etag"]
            elif metadata.get("lastModified"): headers["If-Modified-Since"] = metadata["lastModified"]
        result = self.http.stream(url, target, headers=headers)
        if result.get("notModified"):
            require(cache_ok, "Upstream returned 304 without a verified cached asset")
        else:
            require(digest is None or result["sha256"] == digest, "Official asset digest mismatch")
            atomic_json(meta_path, result, mode=0o600)
        data = target.read_bytes()
        require(0 < len(data) <= MAX_ASSET and (digest is None or sha(data) == digest), "Asset integrity failed")
        self.raw_cache[url] = (target, sha(data))
        return data

    def asset(self, family, set_id, name, data, url=None):
        require(component(name) and 0 < len(data) <= MAX_ASSET, "Invalid asset name/size")
        digest = sha(data); target = self.blobs / digest
        require(not target.is_symlink(), "Linked cache blob refused")
        if not target.exists() or file_sha(target) != digest: target.write_bytes(data)
        item = {"name": name, "sha256": digest, "size": len(data),
                "cloudPath": f"{CLOUD_ROOT}/{family}/{set_id}/{digest}/{name}"}
        if url:
            require(official_url(url), "Invalid official asset URL"); item["officialUrl"] = url
        check_asset(item)
        return item

    def release_candidates(self, family):
        releases = []
        for page in range(1, 4):
            batch = self.http.github(f"/repos/{REPOS[family]}/releases?per_page=20&page={page}")
            require(isinstance(batch, list), "GitHub release response changed")
            releases.extend(batch)
            if len(batch) < 20: break
        selected = []; counts = {}
        for release in sorted(releases, key=lambda r: r.get("published_at") or "", reverse=True):
            if release.get("draft") or re.search(r"(?i)debug|spoof|obfus|(?:^|[-_])pr[-_]?\d+", release.get("tag_name", "")):
                continue
            channel = "beta" if release.get("prerelease") else "stable"
            if counts.get(channel, 0) < 5:
                selected.append((channel, release)); counts[channel] = counts.get(channel, 0) + 1
        require(selected, "No official release is available")
        return selected

    def discover_release(self, family, channel, release):
        require(not release.get("draft") and type(release.get("id")) is int and component(release.get("tag_name")),
                "Malformed official release identity")
        assets = release.get("assets")
        require(isinstance(assets, list) and len(assets) <= 1024, "Malformed release assets")
        require(all(type(a.get("id")) is int and component(a.get("name")) and official_url(a.get("browser_download_url", ""))
                    for a in assets), "Release asset source changed")
        def fetch(asset):
            digest = asset.get("digest") or ""
            require(not digest or re.fullmatch(r"sha256:[a-f0-9]{64}", digest), "Unsupported official asset digest")
            return self.download(asset["browser_download_url"], digest[7:] if digest else None)
        apk_name = choose_apk([a["name"] for a in assets]); apk_asset = next(a for a in assets if a["name"] == apk_name)
        files = {"manager": (apk_name, fetch(apk_asset), apk_asset["browser_download_url"])}; modules = {}
        version, code = apk_metadata(files["manager"][1], family)
        if family in ("kernelsu", "sukisu"):
            for asset in assets:
                name = asset["name"]
                module = re.fullmatch(r"(?:lkm-aarch64-)?(android\d{1,2}-\d{1,2}\.\d{1,2})_(?:kernelsu|sukisu)\.ko(?:\.gz)?", name)
                if module:
                    data = fetch(asset); data = gunzip(data) if name.endswith(".gz") else data
                    validate_elf(data, module_kmi=module[1]); require(module[1] not in modules, "Duplicate KMI module")
                    modules[module[1]] = (name.removesuffix(".gz"), data, None if name.endswith(".gz") else asset["browser_download_url"])
                elif name in ("ksuinit-aarch64", "ksuinit", "sukiinit-aarch64", "sukiinit"):
                    require("init" not in files, "Ambiguous initialization binary")
                    data = fetch(asset); validate_elf(data)
                    files["init"] = (name, data, asset["browser_download_url"])
            require("init" in files and modules and len(modules) <= 128, "Release lacks a complete same-release module/init set")
        kp_version = None
        if family == "apatch":
            require(kpimg_version(files["manager"][1]) == "0.13.9", "APatch kpimg requires an unvalidated Windows engine")
            kp_version = "d09"
        roles = ["magiskboot"] + (["ksud"] if family in ("kernelsu", "sukisu") else ["kptools"] if family == "apatch" else [])
        for role in roles:
            pin = PINNED_TOOLS[role]
            files[role] = (pin["name"], self.download(pin["url"], pin["sha256"]), pin["url"])
        published = release.get("published_at", "")
        require(isinstance(published, str) and published.endswith("Z")
                and dt.datetime.fromisoformat(published.replace("Z", "+00:00")) <= now() + dt.timedelta(minutes=5),
                "Invalid upstream publication time")
        source = {"repo": REPOS[family], "kind": "release", "releaseId": release["id"], "tag": release["tag_name"],
                  "originPublishedAt": published, "managerAssetId": apk_asset["id"], "validation": "static-paired-resources"}
        fingerprint = sha(canonical({"source": source, "files": {k: sha(v[1]) for k, v in files.items()},
                                     "modules": {k: sha(v[1]) for k, v in modules.items()}}))
        set_id = f"{family}-{channel}-r{release['id']}-{fingerprint[:20]}"
        result = {"id": set_id, "family": family, "version": version, "versionCode": code, "channel": channel,
                  "publishedAt": iso(now()), "source": source,
                  "files": {k: self.asset(family, set_id, v[0], v[1], v[2]) for k, v in files.items()},
                  "modules": {k: self.asset(family, set_id, v[0], v[1], v[2]) for k, v in modules.items()}}
        if kp_version: result["kpVersion"] = kp_version
        return result


class OpenList:
    def __init__(self, config, http=None):
        self.config = config; self.base = config["openlistLocalUrl"].rstrip("/")
        self.user_base = config.get("openlistUserBasePath", CLOUD_ROOT).rstrip("/") or "/"
        self.http = http or Http(); self.token = os.environ.get("ROOT_SYNC_OPENLIST_TOKEN", "")
        if not self.token:
            username = os.environ.get("ROOT_SYNC_OPENLIST_USER", "")
            password = os.environ.get("ROOT_SYNC_OPENLIST_PASSWORD", "")
            require(username and password, "OpenList credentials are not configured in the service environment")
            result = self.http.get_json(self.base + "/api/auth/login", data=canonical({"username": username, "password": password}),
                                        method="POST", headers={"Content-Type": "application/json"})
            require(isinstance(result, dict) and result.get("code") == 200,
                    "OpenList login failed; check the restricted account")
            self.token = result.get("data", {}).get("token", "")
        require(isinstance(self.token, str) and self.token and not re.search(r"[\x00-\x1f\x7f]", self.token),
                "Invalid OpenList authentication token")
        self.blocked_hosts = {urllib.parse.urlsplit(config[name]).hostname for name in ("openlistLocalUrl", "openlistUrl", "catalogUrl")}

    def api_path(self, path):
        require(path == CLOUD_ROOT or path.startswith(CLOUD_ROOT + "/"), "Path is outside the resource root")
        if self.user_base == "/": return path
        require(path == self.user_base or path.startswith(self.user_base + "/"), "Account base path does not cover resource root")
        return path[len(self.user_base):] or "/"

    def call(self, api, body, allow_failure=False):
        result = self.http.get_json(self.base + "/api/" + api, data=canonical(body), method="POST",
                                   headers={"Authorization": self.token, "Content-Type": "application/json"})
        require(isinstance(result, dict) and type(result.get("code")) is int, "OpenList response schema changed")
        if not allow_failure:
            require(result["code"] == 200, f"OpenList {api} failed ({result['code']}); check directory permissions")
        return result

    @staticmethod
    def missing(result):
        return result.get("code") in (404, 500) and any(word in result.get("message", "").lower()
                                                       for word in ("not found", "not exist", "failed get parent"))

    def direct_url(self, path, *, guest=False):
        if guest:
            # Exercise the same public full-path request used by domestic clients.
            # Uploader permissions alone do not prove guest download access.
            result = self.http.get_json(self.config["openlistUrl"].rstrip("/") + "/api/fs/get",
                data=canonical({"path": path, "password": ""}), method="POST", headers={"Content-Type": "application/json"})
            require(isinstance(result, dict) and result.get("code") == 200, "Public guest cannot resolve cloud resources")
        else:
            result = self.call("fs/get", {"path": self.api_path(path), "password": ""})
        data = result.get("data", {}); url = data.get("raw_url", ""); parsed = urllib.parse.urlsplit(url)
        require(parsed.scheme == "https" and parsed.hostname and not parsed.username and not parsed.password
                and parsed.hostname not in self.blocked_hosts, "OpenList returned a proxy/insecure direct link")
        headers = {}
        for name, value in data.get("header", {}).items():
            if name.lower() not in ("user-agent", "referer"): continue
            if isinstance(value, list): value = value[0] if len(value) == 1 else ""
            require(isinstance(value, str) and 0 < len(value) <= 2048 and not re.search(r"[\x00-\x1f\x7f]", value),
                    "Invalid netdisk download header")
            headers["User-Agent" if name.lower() == "user-agent" else "Referer"] = value
        return url, headers

    def verify_remote(self, asset, directory):
        check_asset(asset)
        parent = str(PurePosixPath(asset["cloudPath"]).parent)
        self.call("fs/list", {"path": self.api_path(parent), "password": "", "page": 1, "per_page": 100, "refresh": True})
        url, headers = self.direct_url(asset["cloudPath"], guest=True)
        target = Path(directory) / ("roundtrip-" + secrets.token_hex(8))
        try:
            result = self.http.stream(url, target, headers=headers, limit=asset["size"], blocked_hosts=self.blocked_hosts)
            require(result.get("size") == asset["size"] and result.get("sha256") == asset["sha256"],
                    "Cloud round-trip hash/byte-size mismatch")
        finally: target.unlink(missing_ok=True)

    def mkdirs(self, path):
        current = CLOUD_ROOT
        for part in path[len(CLOUD_ROOT) + 1:].split("/"):
            require(component(part), "Unsafe cloud directory")
            current += "/" + part
            result = self.call("fs/get", {"path": self.api_path(current), "password": ""}, allow_failure=True)
            if result["code"] == 200:
                require(result.get("data", {}).get("is_dir") is True, "Cloud directory collides with a file")
            else:
                require(self.missing(result), "Cannot confirm cloud directory absence")
                self.call("fs/mkdir", {"path": self.api_path(current)})

    def upload(self, asset, blob, directory):
        check_asset(asset); blob = Path(blob)
        require(blob.is_file() and not blob.is_symlink() and blob.stat().st_size == asset["size"]
                and file_sha(blob) == asset["sha256"], "Local upload blob failed integrity check")
        self.mkdirs(str(PurePosixPath(asset["cloudPath"]).parent))
        existing = self.call("fs/get", {"path": self.api_path(asset["cloudPath"]), "password": ""}, allow_failure=True)
        if existing["code"] != 200:
            require(self.missing(existing), "Cannot confirm immutable upload path absence")
            with blob.open("rb") as stream:
                result = self.http.get_json(self.base + "/api/fs/put", data=stream, method="PUT", headers={
                    "Authorization": self.token, "File-Path": urllib.parse.quote(self.api_path(asset["cloudPath"]), safe=""),
                    "Content-Length": str(asset["size"]), "Content-Type": "application/octet-stream", "As-Task": "false",
                    "Overwrite": "false", "X-File-Sha256": asset["sha256"], "X-File-Md5": file_sha(blob, "md5")})
            require(isinstance(result, dict) and result.get("code") == 200, "OpenList direct upload failed")
        for attempt in range(3):
            try:
                self.verify_remote(asset, directory); return
            except SyncError:
                if attempt == 2: raise
                time.sleep(2 ** attempt)


def public_url(value):
    require(isinstance(value, str), "Public endpoint is not configured")
    parsed = urllib.parse.urlsplit(value)
    require(parsed.scheme in ("http", "https") and parsed.hostname and not parsed.username and not parsed.password
            and not parsed.query and not parsed.fragment, "Invalid public endpoint")
    return parsed


def directory_path(value, parent):
    path = Path(value); path = path if path.is_absolute() else parent / path
    require(not any(p.is_symlink() for p in [path, *path.parents]), "Linked configuration directory refused")
    return path.resolve()


def load_config(path):
    path = Path(path).resolve(); config = read_json(path)
    require(isinstance(config, dict) and config.get("cloudRoot", CLOUD_ROOT) == CLOUD_ROOT,
            "cloudRoot must match the client resource root")
    for name in ("catalogUrl", "openlistUrl"):
        endpoint = public_url(config.get(name))
        require(name != "openlistUrl" or endpoint.path in ("", "/"),
                "Public OpenList URL must use the origin root")
    local = public_url(config.get("openlistLocalUrl"))
    require(local.hostname in ("127.0.0.1", "localhost", "::1") and local.path in ("", "/"),
            "Uploads/login must use the existing loopback OpenList API")
    base = config.get("openlistUserBasePath", CLOUD_ROOT).rstrip("/") or "/"
    require(base == "/" or CLOUD_ROOT == base or CLOUD_ROOT.startswith(base + "/"), "Restricted account base path does not cover cloudRoot")
    require(base == "/" or base.startswith("/") and all(component(p) for p in base[1:].split("/")), "Invalid account base path")
    config["openlistUserBasePath"] = base
    for name in ("stateDirectory", "catalogDirectory"):
        require(isinstance(config.get(name), str) and config[name], "Missing local directory: " + name)
        config[name] = str(directory_path(config[name], path.parent))
    require(config["stateDirectory"] != config["catalogDirectory"], "Private state and public catalog directories must differ")
    state, public = Path(config["stateDirectory"]), Path(config["catalogDirectory"])
    require(not state.is_relative_to(public) and not public.is_relative_to(state), "Private state and public catalog directories must not contain one another")
    require(component(config.get("keyId")), "Invalid signing key ID")
    require(type(config.get("expireDays", 7)) is int and 1 <= config.get("expireDays", 7) <= 30, "expireDays must be 1..30")
    return config


def initialize(config):
    state, public = Path(config["stateDirectory"]), Path(config["catalogDirectory"])
    state.mkdir(parents=True, exist_ok=True, mode=0o700); public.mkdir(parents=True, exist_ok=True)
    with single_lock(state):
        key_directory = state / "keys"
        require(not (public / "trust.json").exists(), "Public trust already exists; initialization never replaces signing keys")
        keygen(key_directory, config["keyId"])
        trust = read_json(key_directory / "trust.json")
        atomic_json(public / "trust.json", trust)
        write_client_config(config, trust)
    return public / "root-resource-config.json"


def write_client_config(config, trust):
    atomic_json(Path(config["catalogDirectory"]) / "root-resource-config.json", {
        "catalogUrl": config["catalogUrl"], "openlistUrl": config["openlistUrl"], "trustedKeys": trust})


def environment_value(value):
    require(isinstance(value, str) and not re.search(r"[\x00-\x1f\x7f]", value), "Credentials cannot contain control characters")
    # systemd EnvironmentFile quoting, never evaluated as shell code.
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def configure_interactively(config, path):
    """The installer calls this as root; password input never reaches argv/logs."""
    import getpass
    path = Path(path); require(not path.is_symlink(), "Linked configuration file refused")
    def url_input(label, default, *, local=False, root=False):
        value = input(f"{label} [{default}]: ").strip() or default
        parsed = public_url(value)
        require(not local or parsed.hostname in ("127.0.0.1", "localhost", "::1") and parsed.path in ("", "/"),
                "Local OpenList API must use a loopback address")
        require(not root or parsed.path in ("", "/"), "Public OpenList URL must use the origin root")
        return value.rstrip("/")
    config = dict(config)
    previous_public = config["openlistUrl"]
    config["openlistUrl"] = url_input("Public OpenList URL", config["openlistUrl"], root=True)
    config["openlistLocalUrl"] = url_input("Local OpenList API", config["openlistLocalUrl"], local=True)
    default_catalog = config["catalogUrl"] if config["openlistUrl"] == previous_public else config["openlistUrl"] + "/d/root-resources/catalog-v1.json"
    config["catalogUrl"] = url_input("Public catalog URL", default_catalog)
    base = input(f"Restricted account base path [{config['openlistUserBasePath']}]: ").strip() or config["openlistUserBasePath"]
    base = base.rstrip("/") or "/"
    require(base == "/" or base.startswith("/") and all(component(p) for p in base[1:].split("/"))
            and (base == CLOUD_ROOT or CLOUD_ROOT.startswith(base + "/")), "Invalid restricted account base path")
    config["openlistUserBasePath"] = base
    mode = input("OpenList authentication (account/token) [account]: ").strip().lower() or "account"
    require(mode in ("account", "token"), "Authentication must be account or token")
    token, username, password = "", "", ""
    if mode == "token":
        token = getpass.getpass("Restricted OpenList token (hidden): "); require(token, "OpenList token cannot be empty")
    else:
        username = input("Restricted OpenList username: ").strip(); require(username, "Username cannot be empty")
        password = getpass.getpass("Restricted OpenList password (hidden): "); require(password, "Password cannot be empty")
    credentials = path.parent / "credentials.env"
    require(not credentials.is_symlink(), "Linked credential file refused")
    upstream = "ROOT_SYNC_GITHUB_TOKEN="
    if credentials.exists():
        for line in credentials.read_text(encoding="utf-8").splitlines():
            if line.startswith("ROOT_SYNC_GITHUB_TOKEN="): upstream = line
    content = "\n".join(["# Server-local secrets. Do not share or commit.",
                "ROOT_SYNC_OPENLIST_TOKEN=" + environment_value(token),
                "ROOT_SYNC_OPENLIST_USER=" + environment_value(username),
                "ROOT_SYNC_OPENLIST_PASSWORD=" + environment_value(password), upstream, ""])
    temporary = credentials.with_name("credentials.env.new-" + secrets.token_hex(6))
    owner = path.stat()
    try:
        with temporary.open("x", encoding="utf-8", newline="\n") as stream:
            os.chmod(temporary, 0o600); stream.write(content); stream.flush(); os.fsync(stream.fileno())
        os.replace(temporary, credentials)
        atomic_json(path, config, mode=0o640)
        if hasattr(os, "chown"): os.chown(path, owner.st_uid, owner.st_gid)
    finally: temporary.unlink(missing_ok=True)
    trust_file = Path(config["catalogDirectory"]) / "trust.json"
    if trust_file.exists(): write_client_config(config, read_json(trust_file))
    return config


def previous_catalog(config, work):
    path = Path(config["catalogDirectory"]) / "catalog-v1.json"
    if not path.exists(): return None, {"schema": 1, "sequence": 0, "sets": []}
    require(not path.is_symlink() and path.stat().st_size <= MAX_CATALOG, "Unsafe/oversized previous catalog")
    original = path.read_bytes(); envelope = json.loads(original)
    payload = verify_envelope(envelope, read_json(Path(config["catalogDirectory"]) / "trust.json"), work)
    require(len(payload["sets"]) <= 256 and len({s["id"] for s in payload["sets"]}) == len(payload["sets"]),
            "Previous catalog has too many or duplicate resource sets")
    plan_assets(payload)
    return original, payload


def failure_message(error):
    return str(error) if isinstance(error, SyncError) else "Invalid upstream resource: " + type(error).__name__


def sync_resources(config, http=None):
    state = Path(config["stateDirectory"]); state.mkdir(parents=True, exist_ok=True, mode=0o700)
    with single_lock(state), tempfile.TemporaryDirectory(prefix="sync-", dir=state) as work_name:
        work = Path(work_name); original, previous = previous_catalog(config, work)
        detector = Detector(config, state, http or Http(os.environ.get("ROOT_SYNC_GITHUB_TOKEN", "")))
        current = {s["id"]: s for s in previous["sets"]}; accepted = []; failures = []
        remote = None
        for family in REPOS:
            try:
                candidates = detector.release_candidates(family)
            except (SyncError, ValueError, KeyError, TypeError) as error:
                failures.append({"family": family, "reason": failure_message(error)}); continue
            satisfied = set()
            for channel, release in candidates:
                if channel in satisfied: continue
                try:
                    item = detector.discover_release(family, channel, release)
                    if item["id"] in current:
                        satisfied.add(channel); continue
                    # Upload and verify the whole set before it can enter the catalog.
                    if remote is None: remote = OpenList(config)
                    assets = plan_assets({"sets": [item]})
                    for asset in assets.values(): remote.upload(asset, detector.blobs / asset["sha256"], work)
                    current[item["id"]] = item; accepted.append(item["id"]); satisfied.add(channel)
                except (SyncError, ValueError, KeyError, TypeError, IndexError, zipfile.BadZipFile, struct.error) as error:
                    failures.append({"family": family, "channel": channel, "reason": failure_message(error)})
        report = {"checkedAt": iso(now()), "acceptedSetIds": accepted, "failures": failures,
                  "validation": "static paired-resource validation; Windows engines remain pinned"}
        atomic_json(state / "status.json", report, mode=0o600)
        require(current, "No complete verified cloud resource set is available; catalog was not published")
        published = now(); sequence = max(int(time.time() * 1000), previous["sequence"] + 1)
        require(sequence < 2 ** 53, "Catalog sequence overflow")
        payload = {"schema": 1, "sequence": sequence, "publishedAt": iso(published),
                   "expiresAt": iso(published + dt.timedelta(days=config.get("expireDays", 7))),
                   "sets": retain_sets(list(current.values()))}
        envelope = sign_payload(payload, config["keyId"], state / "keys" / "catalog-private.pem", work)
        verify_envelope(envelope, read_json(Path(config["catalogDirectory"]) / "trust.json"), work)
        target = Path(config["catalogDirectory"]) / "catalog-v1.json"
        require((target.read_bytes() if target.exists() else None) == original, "Catalog changed during synchronization; refusing overwrite")
        require(len(canonical(envelope)) <= MAX_CATALOG, "Signed catalog is too large")
        atomic_json(target, envelope)
        return report


def check_chain(config, *, roundtrip=False):
    state = Path(config["stateDirectory"]); state.mkdir(parents=True, exist_ok=True, mode=0o700)
    with single_lock(state), tempfile.TemporaryDirectory(prefix="check-", dir=state) as directory:
        remote = OpenList(config)
        remote.call("fs/list", {"path": remote.api_path(CLOUD_ROOT), "password": "", "page": 1, "per_page": 10, "refresh": True})
        if roundtrip:
            data = secrets.token_bytes(32768); digest = sha(data); name = "chain-check.bin"
            asset = {"name": name, "size": len(data), "sha256": digest,
                     "cloudPath": f"{CLOUD_ROOT}/magisk/check-{int(time.time())}/{digest}/{name}"}
            target = Path(directory) / name; target.write_bytes(data); remote.upload(asset, target, directory)
        path = Path(config["catalogDirectory"]) / "catalog-v1.json"
        if path.exists():
            served = Http().get_json(config["catalogUrl"], limit=MAX_CATALOG)
            require(served == read_json(path), "Public catalog differs from local signed catalog")
            verify_envelope(served, read_json(Path(config["catalogDirectory"]) / "trust.json"), directory)
        else:
            trust_url = config["catalogUrl"].rsplit("/", 1)[0] + "/trust.json"
            require(Http().get_json(trust_url, limit=MAX_CATALOG) == read_json(Path(config["catalogDirectory"]) / "trust.json"),
                    "Public OpenList local mount is not serving the generated trust file")
        if roundtrip:
            atomic_json(state / "chain-check.json", {"checkedAt": iso(now()), "configSha256": sha(canonical(config)),
                        "roundtrip": "ok", "publicMount": "ok"}, mode=0o600)
        return {"permissions": "ok", "roundtrip": "ok" if roundtrip else "not-run", "publicCatalog": "ok" if path.exists() else "not-published"}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("init", "configure", "sync", "check"))
    parser.add_argument("--config", required=True, help="Local JSON configuration; secrets belong in the service environment")
    parser.add_argument("--roundtrip", action="store_true", help="check: upload a 32-KiB test file and verify the netdisk HTTPS direct download")
    args = parser.parse_args(argv)
    try:
        config = load_config(args.config)
        if args.command == "configure":
            configure_interactively(config, args.config); print("Configuration saved locally; credentials were not printed.")
        elif args.command == "init":
            output = initialize(config); print("Initialized signing keys; copy this public client configuration once: " + str(output))
        elif args.command == "check":
            result = check_chain(config, roundtrip=args.roundtrip)
            print("Checks: " + ", ".join(f"{key}={value}" for key, value in result.items()))
        else:
            result = sync_resources(config)
            print(f"Published signed catalog: {len(result['acceptedSetIds'])} new complete sets; {len(result['failures'])} skipped candidates")
        return 0
    except (SyncError, OSError, ValueError, KeyError, TypeError, IndexError, EOFError, struct.error, zipfile.BadZipFile) as error:
        print("Synchronization stopped: " + failure_message(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
