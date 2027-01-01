#!/usr/bin/env python3
"""PHANTOM DJ — Automated Release Packaging, Build Identity, Signing & Upgrade Acceptance Verifier.

Runs with Python 3 standard library only on both Linux (Android CI) and Windows CI.
Modes:
  --self-test               Run deterministic positive/negative acceptance tests in a temp dir.
  --check-static            Verify repository version consistency, CI gating, and installer invariants.
  --verify-windows-dist DIR Verify staged Windows dist metadata, bare-basename SHA-256 hashes, ZIP contents, and test gates.
  --verify-android-dist DIR Verify staged Android dist metadata, APK SHA-256 hashes, signing schemes, and manifest consistency.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

EXPECTED_WIN_APP_ID = "{8D6B2A14-4C9E-4B18-9F52-7B01A5C4D109}"
EXPECTED_ANDROID_PKG = "org.filadj.studio"
HEX40_RE = re.compile(r"^[0-9a-f]{40}$")
HEX64_RE = re.compile(r"^[0-9a-f]{64}$")


class PackagingError(RuntimeError):
    pass


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def canonical_version(repo_root: pathlib.Path) -> str:
    cmake = (repo_root / "fila-dj/native_app/CMakeLists.txt").read_text(encoding="utf-8")
    m = re.search(r"project\(djfila_studio VERSION ([0-9]+\.[0-9]+\.[0-9]+)", cmake)
    if not m:
        raise PackagingError("Cannot find canonical project(djfila_studio VERSION ...) in native_app/CMakeLists.txt")
    return m.group(1)


def parse_sha256_file(path: pathlib.Path) -> dict[str, str]:
    if not path.is_file():
        raise PackagingError(f"Missing checksum file: {path}")
    entries: dict[str, str] = {}
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if not m:
            raise PackagingError(f"Malformed SHA-256 entry at {path.name}:{lineno}: {raw!r}")
        digest = m.group(1).lower()
        filename = m.group(2).strip()
        if "/" in filename or "\\" in filename:
            raise PackagingError(
                f"Checksum entry must use bare basename (no directory prefix) at {path.name}:{lineno}: {filename!r}"
            )
        if filename in entries:
            raise PackagingError(f"Duplicate checksum entry for {filename!r} in {path.name}")
        entries[filename] = digest
    if not entries:
        raise PackagingError(f"Checksum file is empty: {path}")
    return entries


def check_static(repo_root: pathlib.Path) -> None:
    ver = canonical_version(repo_root)

    # 1. Version consistency across CMake, C++ app identity, and Inno Setup defaults.
    main_cpp = (repo_root / "fila-dj/native_app/src/main.cpp").read_text(encoding="utf-8")
    if f'setApplicationVersion(QStringLiteral("{ver}"))' not in main_cpp:
        raise PackagingError(f"native_app/src/main.cpp applicationVersion does not match {ver}")
    if 'setApplicationName(QStringLiteral("DjFila"))' not in main_cpp:
        raise PackagingError("native_app/src/main.cpp must preserve applicationName('DjFila') for settings/catalog migration")

    backend_hpp = (repo_root / "fila-dj/native_app/src/studio_backend.hpp").read_text(encoding="utf-8")
    if f'QStringLiteral("{ver}")' not in backend_hpp:
        raise PackagingError(f"native_app/src/studio_backend.hpp version() does not match {ver}")

    rc_in = repo_root / "fila-dj/native_app/resources/windows/phantom.rc.in"
    if not rc_in.is_file():
        raise PackagingError("Missing fila-dj/native_app/resources/windows/phantom.rc.in")
    rc_text = rc_in.read_text(encoding="utf-8")
    for token in ("@PROJECT_VERSION@", "@PHANTOM_BUILD_NUMBER@", "@PHANTOM_BUILD_ID@", "@PHANTOM_SOURCE_COMMIT@"):
        if token not in rc_text:
            raise PackagingError(f"phantom.rc.in missing build-identity token {token}")

    # 2. Inno Setup installer upgrade compatibility and user-data preservation invariants.
    iss_text = (repo_root / "fila-dj/scripts/windows/phantom-setup.iss").read_text(encoding="utf-8")
    required_iss = [
        f'#define MyAppVersion "{ver}"',
        "AppId={{" + EXPECTED_WIN_APP_ID.lstrip("{"),
        "CloseApplications=yes",
        "CloseApplicationsFilter=PHANTOM.exe",
        "UsePreviousAppDir=yes",
        "VersionInfoVersion={#MyAppVersion}.{#MyAppBuild}",
        "VersionInfoProductTextVersion={#MyAppBuildId}",
    ]
    for needle in required_iss:
        if needle not in iss_text:
            raise PackagingError(f"phantom-setup.iss missing required directive: {needle}")
    for forbidden_section in ("[UninstallDelete]", "[InstallDelete]"):
        if forbidden_section.lower() in iss_text.lower():
            raise PackagingError(
                f"phantom-setup.iss must not define {forbidden_section} without explicit review (protects user data)"
            )

    # 3. Android manifest package identity & backup/upgrade invariants.
    manifest_path = repo_root / "fila-dj/native_app/android/AndroidManifest.xml"
    tree = ET.parse(manifest_path)
    root = tree.getroot()
    ns = "{http://schemas.android.com/apk/res/android}"
    if root.get("package") != EXPECTED_ANDROID_PKG:
        raise PackagingError(f"AndroidManifest.xml package mismatch: {root.get('package')!r}")
    app = root.find("application")
    if app is None or app.get(ns + "allowBackup") != "true":
        raise PackagingError("AndroidManifest.xml must preserve android:allowBackup='true'")
    uses_sdk = root.find("uses-sdk")
    if uses_sdk is None or uses_sdk.get(ns + "minSdkVersion") != "28" or uses_sdk.get(ns + "targetSdkVersion") != "35":
        raise PackagingError("AndroidManifest.xml must preserve minSdkVersion=28 and targetSdkVersion=35")

    # 4. Windows CI gating invariants: unconditional regression suite (including main) BEFORE verified upload.
    win_wf = (repo_root / ".github/workflows/windows-build.yml").read_text(encoding="utf-8")
    if not re.search(r"branches:\s*\[[^\]]*\bmain\b", win_wf):
        raise PackagingError("windows-build.yml must run on main pushes")

    test_step_idx = win_wf.find("- name: Run full native and Qt regression suite")
    pkg_step_idx = win_wf.find("- name: Run Windows installer, upgrade, data-preservation, and hash acceptance checks")
    verified_upload_idx = win_wf.find("- name: Upload verified Windows release candidate")
    diag_upload_idx = win_wf.find("- name: Upload diagnostic-only artifacts on failure")
    if min(test_step_idx, pkg_step_idx, verified_upload_idx, diag_upload_idx) < 0:
        raise PackagingError("windows-build.yml missing required test, packaging acceptance, or upload steps")
    if not (test_step_idx < pkg_step_idx < verified_upload_idx < diag_upload_idx):
        raise PackagingError(
            "windows-build.yml step ordering violation: full regression tests and packaging checks must precede verified upload"
        )

    test_block = win_wf[test_step_idx:pkg_step_idx]
    if re.search(r"^\s+if:", test_block, re.MULTILINE):
        raise PackagingError("windows-build.yml regression test step must run unconditionally (no branch-skipping if:)")
    if "test-windows.ps1" not in test_block:
        raise PackagingError("windows-build.yml regression test step must execute scripts/test-windows.ps1")

    verified_block = win_wf[verified_upload_idx:diag_upload_idx]
    if "if: success()" not in verified_block:
        raise PackagingError("windows-build.yml verified candidate upload must be gated with 'if: success()'")
    if "if: always()" in verified_block:
        raise PackagingError("windows-build.yml verified candidate upload must never use 'if: always()'")

    diag_block = win_wf[diag_upload_idx:]
    if "if: failure()" not in diag_block or "PHANTOM-Windows-x64-FAILED-DIAGNOSTICS" not in diag_block:
        raise PackagingError("windows-build.yml failure upload must be clearly labeled diagnostic-only with 'if: failure()'")
    if "PHANTOM-Setup-x64.exe" in diag_block or "PHANTOM-Portable-x64.zip" in diag_block:
        raise PackagingError("windows-build.yml failure diagnostics must never publish unverified installer/portable binaries")

    # 5. Android CI invariants: verified upload on success, diagnostic-only on failure, secrets never hardcoded.
    and_wf = (repo_root / ".github/workflows/android-build.yml").read_text(encoding="utf-8")
    if not re.search(r"branches:\s*\[[^\]]*\bmain\b", and_wf):
        raise PackagingError("android-build.yml must run on main pushes")
    if "secrets.PHANTOM_ANDROID_KEYSTORE_B64" not in and_wf:
        raise PackagingError("android-build.yml must preserve secure PHANTOM_ANDROID_KEYSTORE_B64 secret configuration")
    if "apksigner\" verify --verbose --print-certs" not in and_wf:
        raise PackagingError("android-build.yml must run apksigner verify --verbose --print-certs")
    for required_and in ("Number of signers: 1", "sdkVersion:'28'", "targetSdkVersion:'35'"):
        if required_and not in and_wf:
            raise PackagingError(f"android-build.yml missing mandatory signing/SDK check: {required_and}")
    and_verified_idx = and_wf.find("- name: Upload Android APK artifact")
    and_diag_idx = and_wf.find("- name: Upload diagnostic-only artifacts on failure")
    if min(and_verified_idx, and_diag_idx) < 0 or not (and_verified_idx < and_diag_idx):
        raise PackagingError("android-build.yml must have verified APK upload followed by diagnostic failure upload")
    if "if: success()" not in and_wf[and_verified_idx:and_diag_idx]:
        raise PackagingError("android-build.yml APK upload must be gated with 'if: success()'")
    and_diag_block = and_wf[and_diag_idx:]
    if "if: failure()" not in and_diag_block or ".apk" in and_diag_block:
        raise PackagingError("android-build.yml failure diagnostics must use 'if: failure()' and exclude .apk binaries")

    # 6. Windows installer acceptance test safety invariants: refuse existing install and non-CI execution.
    win_pkg_test = (repo_root / "fila-dj/scripts/test-windows-packaging.ps1").read_text(encoding="utf-8")
    for guard_needle in ("$env:GITHUB_ACTIONS", "AllowLocalInstallTest", "HKLM:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall", "InstalledByThisTest"):
        if guard_needle not in win_pkg_test:
            raise PackagingError(f"test-windows-packaging.ps1 missing disposable-CI / existing-install safety guard: {guard_needle}")


def verify_windows_dist(
    dist_dir: pathlib.Path,
    expected_version: str,
    expected_commit: str | None = None,
    expected_build_number: int | None = None,
    require_installer: bool = False,
    mark_verified: bool = False,
) -> dict:
    meta_path = dist_dir / "PHANTOM-Windows-x64.json"
    sha_path = dist_dir / "PHANTOM-Windows-x64.sha256"
    if not meta_path.is_file():
        raise PackagingError(f"Missing Windows metadata file: {meta_path}")
    meta = json.loads(meta_path.read_text(encoding="utf-8-sig"))

    if meta.get("platform") != "windows-x64":
        raise PackagingError(f"Unexpected Windows platform field: {meta.get('platform')!r}")
    if meta.get("version") != expected_version:
        raise PackagingError(f"Version mismatch: got {meta.get('version')!r}, expected {expected_version!r}")
    build_num = meta.get("buildNumber")
    if not isinstance(build_num, int) or build_num <= 0 or meta.get("build") != build_num:
        raise PackagingError(f"Inconsistent build/buildNumber in Windows metadata: {meta.get('build')!r} / {build_num!r}")
    if expected_build_number is not None and build_num != expected_build_number:
        raise PackagingError(f"Build number mismatch: got {build_num}, expected {expected_build_number}")

    commit = str(meta.get("sourceCommit", "")).lower()
    if not HEX40_RE.match(commit):
        raise PackagingError(f"Windows metadata sourceCommit must be a 40-char lowercase Git SHA, got: {commit!r}")
    if expected_commit is not None and commit != expected_commit.lower():
        raise PackagingError(f"Commit mismatch: got {commit}, expected {expected_commit.lower()}")
    short_commit = meta.get("shortCommit")
    if short_commit != commit[:12]:
        raise PackagingError(f"shortCommit mismatch: got {short_commit!r}, expected {commit[:12]!r}")
    expected_build_id = f"{expected_version}+{build_num}.g{short_commit}"
    if meta.get("buildId") != expected_build_id:
        raise PackagingError(f"buildId mismatch: got {meta.get('buildId')!r}, expected {expected_build_id!r}")

    if meta.get("installerAppId") != EXPECTED_WIN_APP_ID:
        raise PackagingError(f"installerAppId mismatch: got {meta.get('installerAppId')!r}")
    if meta.get("hardwareVerified") is not False:
        raise PackagingError("CI builds must report hardwareVerified=false (physical hardware tests are separate)")
    if meta.get("automatedTests") != "passed":
        raise PackagingError(f"Windows automatedTests gate has not passed: {meta.get('automatedTests')!r}")
    if meta.get("startupVerification") != "passed":
        raise PackagingError(f"Windows startupVerification gate has not passed: {meta.get('startupVerification')!r}")

    sha_entries = parse_sha256_file(sha_path)
    artifacts = meta.get("artifacts")
    if not isinstance(artifacts, list) or not artifacts:
        raise PackagingError("Windows metadata artifacts list is empty")

    meta_by_file: dict[str, dict] = {}
    for item in artifacts:
        fname = item.get("file")
        if not isinstance(fname, str) or "/" in fname or "\\" in fname:
            raise PackagingError(f"Invalid artifact filename in metadata: {fname!r}")
        meta_by_file[fname] = item

    required_files = ["PHANTOM-Portable-x64.zip"]
    if require_installer:
        required_files.append("PHANTOM-Setup-x64.exe")
    for req in required_files:
        if req not in meta_by_file:
            raise PackagingError(f"Missing required artifact in JSON metadata: {req}")
        if req not in sha_entries:
            raise PackagingError(f"Missing required artifact in {sha_path.name}: {req}")

    if set(meta_by_file.keys()) != set(sha_entries.keys()):
        raise PackagingError(
            f"Artifact mismatch between JSON ({sorted(meta_by_file)}) and SHA-256 file ({sorted(sha_entries)})"
        )

    for fname, expected_hash in sha_entries.items():
        fpath = dist_dir / fname
        if not fpath.is_file():
            raise PackagingError(f"Listed artifact file does not exist: {fpath}")
        actual_size = fpath.stat().st_size
        if actual_size <= 0:
            raise PackagingError(f"Artifact file is empty: {fpath}")
        actual_hash = sha256_file(fpath)
        if actual_hash != expected_hash:
            raise PackagingError(f"SHA-256 mismatch for {fname}: file={actual_hash}, sha256={expected_hash}")
        rec = meta_by_file[fname]
        if rec.get("sha256") != actual_hash or rec.get("bytes") != actual_size:
            raise PackagingError(f"Metadata hash/size mismatch for {fname}")

    # Verify Portable ZIP structure.
    portable_zip = dist_dir / "PHANTOM-Portable-x64.zip"
    with zipfile.ZipFile(portable_zip) as zf:
        names = {n.replace("\\", "/") for n in zf.namelist()}
        for required_member in ("PHANTOM.exe", "THIRD_PARTY_LICENSES.txt", "platforms/qwindows.dll"):
            if required_member not in names:
                raise PackagingError(f"Portable ZIP missing required bundle member: {required_member}")

    if mark_verified:
        meta["packageAcceptanceChecks"] = "passed"
        meta["releaseCandidateVerified"] = True
        meta_path.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def verify_android_dist(
    dist_dir: pathlib.Path,
    expected_version: str,
    expected_commit: str | None = None,
    expected_build_number: int | None = None,
    expected_abi: str = "arm64-v8a",
) -> dict:
    meta_path = dist_dir / "PHANTOM-Android-build.json"
    if not meta_path.is_file():
        raise PackagingError(f"Missing Android metadata file: {meta_path}")
    meta = json.loads(meta_path.read_text(encoding="utf-8"))

    if expected_abi not in ("arm64-v8a", "armeabi-v7a"):
        raise PackagingError(f"Unsupported expected Android ABI: {expected_abi}")
    if meta.get("platform") != f"android-{expected_abi}":
        raise PackagingError(f"Unexpected Android platform field: {meta.get('platform')!r}")
    if meta.get("packageId") != EXPECTED_ANDROID_PKG:
        raise PackagingError(f"Android packageId mismatch: {meta.get('packageId')!r}")
    if meta.get("minSdkVersion") != 28 or meta.get("targetSdkVersion") != 35:
        raise PackagingError(
            f"Android SDK mismatch: min={meta.get('minSdkVersion')!r}, target={meta.get('targetSdkVersion')!r}"
        )
    if meta.get("version") != expected_version:
        raise PackagingError(f"Version mismatch: got {meta.get('version')!r}, expected {expected_version!r}")

    build_num = meta.get("buildNumber")
    if not isinstance(build_num, int) or build_num <= 0 or meta.get("versionCode") != build_num:
        raise PackagingError(f"Inconsistent buildNumber/versionCode: {build_num!r} / {meta.get('versionCode')!r}")
    if expected_build_number is not None and build_num != expected_build_number:
        raise PackagingError(f"Build number mismatch: got {build_num}, expected {expected_build_number}")

    commit = str(meta.get("sourceCommit", "")).lower()
    if not HEX40_RE.match(commit):
        raise PackagingError(f"Android sourceCommit must be a 40-char lowercase Git SHA, got: {commit!r}")
    if expected_commit is not None and commit != expected_commit.lower():
        raise PackagingError(f"Commit mismatch: got {commit}, expected {expected_commit.lower()}")
    short_commit = meta.get("shortCommit")
    if short_commit != commit[:12]:
        raise PackagingError(f"shortCommit mismatch: got {short_commit!r}, expected {commit[:12]!r}")

    expected_build_id = f"{expected_version}+{build_num}.g{short_commit}"
    if meta.get("buildId") != expected_build_id or meta.get("versionName") != expected_build_id:
        raise PackagingError(
            f"Android buildId/versionName mismatch: buildId={meta.get('buildId')!r}, versionName={meta.get('versionName')!r}, expected={expected_build_id!r}"
        )

    signing_mode = meta.get("signingMode")
    if signing_mode not in ("persistent-test-key", "fresh-install-only"):
        raise PackagingError(f"Invalid Android signingMode: {signing_mode!r}")
    expected_upgrade = signing_mode == "persistent-test-key"
    if meta.get("inPlaceUpgradeEligible") is not expected_upgrade:
        raise PackagingError(
            f"inPlaceUpgradeEligible ({meta.get('inPlaceUpgradeEligible')!r}) inconsistent with signingMode ({signing_mode!r})"
        )
    if meta.get("signerCount") != 1:
        raise PackagingError(f"Android APK must have exactly 1 signer, got signerCount={meta.get('signerCount')!r}")
    signer_sha = str(meta.get("signerCertSha256", "")).lower()
    if not HEX64_RE.match(signer_sha):
        raise PackagingError(f"Invalid signerCertSha256 in Android metadata: {signer_sha!r}")
    schemes = meta.get("apkSignatureSchemes")
    if not isinstance(schemes, dict) or not all(isinstance(schemes.get(k), bool) for k in ("v1", "v2", "v3")):
        raise PackagingError(f"Invalid apkSignatureSchemes metadata: {schemes!r}")

    if meta.get("automatedChecks") != "passed":
        raise PackagingError(f"Android automatedChecks must be 'passed', got: {meta.get('automatedChecks')!r}")
    if meta.get("hardwareVerified") is not False:
        raise PackagingError("CI builds must report hardwareVerified=false (physical hardware tests are separate)")

    apk_name = meta.get("file")
    if not isinstance(apk_name, str) or "/" in apk_name or "\\" in apk_name:
        raise PackagingError(f"Invalid APK filename: {apk_name!r}")
    apk_path = dist_dir / apk_name
    sha_path = dist_dir / f"{apk_name}.sha256"
    if not apk_path.is_file():
        raise PackagingError(f"Missing APK file: {apk_path}")
    sha_entries = parse_sha256_file(sha_path)
    if list(sha_entries.keys()) != [apk_name]:
        raise PackagingError(f"Unexpected entries in {sha_path.name}: {list(sha_entries.keys())}")
    actual_hash = sha256_file(apk_path)
    actual_size = apk_path.stat().st_size
    if actual_size <= 0 or actual_hash != sha_entries[apk_name] or actual_hash != meta.get("sha256") or actual_size != meta.get("bytes"):
        raise PackagingError("Android APK hash or size mismatch between APK, .sha256, and JSON metadata")

    for aux in ("signer.txt", "badging.txt", "manifest.txt"):
        if not (dist_dir / aux).is_file():
            raise PackagingError(f"Missing Android verification evidence file: {aux}")
    signer_txt = (dist_dir / "signer.txt").read_text(encoding="utf-8")
    if not re.search(r"^Verifies$", signer_txt, re.MULTILINE):
        raise PackagingError("Android signer.txt missing apksigner 'Verifies' confirmation")
    signer_lines = signer_txt.splitlines()
    signer_counts = [line for line in signer_lines if line.startswith("Number of signers:")]
    if len(signer_counts) != 1 or not re.fullmatch(r"Number of signers:[ \t]*1", signer_counts[0]):
        raise PackagingError("Android signer.txt must report exactly 'Number of signers: 1'")
    cert_lines = [line for line in signer_lines if line.startswith("Signer #1 certificate SHA-256 digest:")]
    cert_m = re.fullmatch(r"Signer #1 certificate SHA-256 digest:[ \t]*([0-9a-fA-F]{64})", cert_lines[0]) if len(cert_lines) == 1 else None
    if not cert_m or cert_m.group(1).lower() != signer_sha:
        raise PackagingError("Android signer.txt certificate SHA-256 digest does not match metadata")

    # The workflow runs the real apksigner verification. Here independently
    # require its anchored report to agree with every metadata flag; absence
    # or duplicated/malformed evidence is not equivalent to false.
    actual_schemes: dict[str, bool] = {}
    for label in ("v1", "v2", "v3"):
        prefix = f"Verified using {label} scheme"
        lines = [line for line in signer_lines if line.startswith(prefix)]
        pattern = rf"{re.escape(prefix)} \([^()\r\n]+\):[ \t]*(true|false)[ \t]*"
        match = re.fullmatch(pattern, lines[0]) if len(lines) == 1 else None
        if not match:
            raise PackagingError(f"Android signer.txt must report exactly one valid {label} scheme line")
        actual_schemes[label] = match.group(1) == "true"
    if any(actual_schemes[label] != schemes[label] for label in actual_schemes):
        raise PackagingError(f"Android signer.txt signature scheme flags do not match JSON metadata: report={actual_schemes!r}, JSON={schemes!r}")
    # minSdkVersion 28: require actual v2 or v3 verification; v1-only is not accepted.
    if not (actual_schemes["v2"] or actual_schemes["v3"]):
        raise PackagingError(f"APK Signature Scheme v2 or v3 must be verified true: {actual_schemes!r}")

    badging = (dist_dir / "badging.txt").read_text(encoding="utf-8")
    if (
        f"package: name='{EXPECTED_ANDROID_PKG}'" not in badging
        or f"versionCode='{build_num}'" not in badging
        or f"versionName='{expected_build_id}'" not in badging
    ):
        raise PackagingError("Android badging.txt does not match metadata packageId/versionCode/versionName")
    if "sdkVersion:'28'" not in badging or "targetSdkVersion:'35'" not in badging:
        raise PackagingError("Android badging.txt missing expected sdkVersion:'28' / targetSdkVersion:'35'")
    if expected_abi == "armeabi-v7a":
        native_lines = [line for line in badging.splitlines() if line.startswith("native-code:")]
        if len(native_lines) != 1 or native_lines[0].split() != ["native-code:", "'armeabi-v7a'"]:
            raise PackagingError("ARM32 badging must declare only armeabi-v7a")
        if not apk_name.endswith("-armeabi-v7a.apk"):
            raise PackagingError("ARM32 APK filename must identify its ABI")
        with zipfile.ZipFile(apk_path) as apk:
            libraries = [n for n in apk.namelist() if n.startswith("lib/") and n.endswith(".so")]
            if not libraries or "lib/armeabi-v7a/libdjfila_studio_armeabi-v7a.so" not in libraries:
                raise PackagingError("ARM32 app native module not found")
            for name in libraries:
                if not name.startswith("lib/armeabi-v7a/"):
                    raise PackagingError(f"Unexpected APK native ABI: {name}")
                with apk.open(name) as lib:
                    header = lib.read(20)
                # ELFCLASS32, ELFDATA2LSB, EM_ARM (40)
                if len(header) != 20 or header[:6] != b"\x7fELF\x01\x01" or int.from_bytes(header[18:20], "little") != 40:
                    raise PackagingError(f"Not a 32-bit ARM ELF binary: {name}")
    return meta


def _assert_raises(fn, expected_substr: str) -> None:
    try:
        fn()
    except PackagingError as exc:
        if expected_substr not in str(exc):
            raise AssertionError(f"Expected error containing {expected_substr!r}, got: {exc!r}") from exc
        return
    raise AssertionError(f"Expected PackagingError containing {expected_substr!r}, but call succeeded")


def run_self_test() -> None:
    commit = "568be34b1b15781bc5020dba35509a5cd4ef4e3f"
    short = commit[:12]
    ver = "0.7.0"
    build_num = 195
    build_id = f"{ver}+{build_num}.g{short}"

    with tempfile.TemporaryDirectory(prefix="phantom_pkg_test_") as td:
        root = pathlib.Path(td)

        # --- Windows positive + negative tests ---
        wdir = root / "win"
        wdir.mkdir()
        zip_path = wdir / "PHANTOM-Portable-x64.zip"
        with zipfile.ZipFile(zip_path, "w") as zf:
            zf.writestr("PHANTOM.exe", b"MZ-fake-exe")
            zf.writestr("THIRD_PARTY_LICENSES.txt", b"licenses")
            zf.writestr("platforms/qwindows.dll", b"dll")
        setup_path = wdir / "PHANTOM-Setup-x64.exe"
        setup_path.write_bytes(b"MZ-fake-installer")

        zh = sha256_file(zip_path)
        sh = sha256_file(setup_path)
        (wdir / "PHANTOM-Windows-x64.sha256").write_text(
            f"{sh}  PHANTOM-Setup-x64.exe\n{zh}  PHANTOM-Portable-x64.zip\n", encoding="ascii"
        )
        base_win_meta = {
            "name": "PHANTOM",
            "tagline": "Command the Sound.",
            "platform": "windows-x64",
            "version": ver,
            "build": build_num,
            "buildNumber": build_num,
            "buildId": build_id,
            "sourceCommit": commit,
            "shortCommit": short,
            "refName": "release-packaging-reliability",
            "runId": "12345",
            "installerAppId": EXPECTED_WIN_APP_ID,
            "automatedTests": "passed",
            "startupVerification": "passed",
            "packageAcceptanceChecks": "pending",
            "releaseCandidateVerified": False,
            "hardwareVerified": False,
            "artifacts": [
                {"file": "PHANTOM-Setup-x64.exe", "bytes": setup_path.stat().st_size, "sha256": sh},
                {"file": "PHANTOM-Portable-x64.zip", "bytes": zip_path.stat().st_size, "sha256": zh},
            ],
        }
        (wdir / "PHANTOM-Windows-x64.json").write_text(json.dumps(base_win_meta, indent=2), encoding="utf-8")

        verified = verify_windows_dist(
            wdir, expected_version=ver, expected_commit=commit, expected_build_number=build_num,
            require_installer=True, mark_verified=True,
        )
        assert verified["releaseCandidateVerified"] is True
        assert verified["packageAcceptanceChecks"] == "passed"

        # Reject dist/ prefix in .sha256
        (wdir / "PHANTOM-Windows-x64.sha256").write_text(
            f"{sh}  dist/PHANTOM-Setup-x64.exe\n{zh}  dist/PHANTOM-Portable-x64.zip\n", encoding="ascii"
        )
        _assert_raises(lambda: verify_windows_dist(wdir, ver, commit, build_num, True), "bare basename")

        # Reject corrupted file hash
        (wdir / "PHANTOM-Windows-x64.sha256").write_text(
            f"{'0' * 64}  PHANTOM-Setup-x64.exe\n{zh}  PHANTOM-Portable-x64.zip\n", encoding="ascii"
        )
        _assert_raises(lambda: verify_windows_dist(wdir, ver, commit, build_num, True), "SHA-256 mismatch")

        # Restore valid .sha256 and reject failed tests
        (wdir / "PHANTOM-Windows-x64.sha256").write_text(
            f"{sh}  PHANTOM-Setup-x64.exe\n{zh}  PHANTOM-Portable-x64.zip\n", encoding="ascii"
        )
        bad_tests = dict(base_win_meta, automatedTests="failed")
        (wdir / "PHANTOM-Windows-x64.json").write_text(json.dumps(bad_tests), encoding="utf-8")
        _assert_raises(lambda: verify_windows_dist(wdir, ver, commit, build_num, True), "automatedTests")

        # Reject claimed hardwareVerified=true in CI
        bad_hw = dict(base_win_meta, hardwareVerified=True)
        (wdir / "PHANTOM-Windows-x64.json").write_text(json.dumps(bad_hw), encoding="utf-8")
        _assert_raises(lambda: verify_windows_dist(wdir, ver, commit, build_num, True), "hardwareVerified=false")

        # --- Android positive + negative tests ---
        adir = root / "android"
        adir.mkdir()
        apk_name = f"PHANTOM-{ver}-{build_num}-arm64-v8a.apk"
        apk_path = adir / apk_name
        apk_path.write_bytes(b"PK-fake-apk")
        ah = sha256_file(apk_path)
        (adir / f"{apk_name}.sha256").write_text(f"{ah}  {apk_name}\n", encoding="ascii")
        def signer_report(schemes: dict[str, bool]) -> str:
            labels = {"v1": "JAR signing", "v2": "APK Signature Scheme v2", "v3": "APK Signature Scheme v3"}
            return (
                "Verifies\n"
                + "".join(f"Verified using {label} scheme ({description}): {str(schemes[label]).lower()}\n"
                          for label, description in labels.items())
                # apksigner may also report v3.1/v4; neither substitutes for an exact v3 line.
                + "Verified using v3.1 scheme (APK Signature Scheme v3.1): false\n"
                + "Verified using v4 scheme (APK Signature Scheme v4): false\n"
                + "Number of signers: 1\n"
                + f"Signer #1 certificate SHA-256 digest: {'a' * 64}\n"
            )

        valid_signer = signer_report({"v1": False, "v2": False, "v3": True})
        valid_badging = (
            f"package: name='org.filadj.studio' versionCode='{build_num}' versionName='{build_id}'\n"
            "sdkVersion:'28'\n"
            "targetSdkVersion:'35'\n"
        )
        (adir / "signer.txt").write_text(valid_signer, encoding="utf-8")
        (adir / "badging.txt").write_text(valid_badging, encoding="utf-8")
        (adir / "manifest.txt").write_text("android:allowBackup\n", encoding="utf-8")
        base_and_meta = {
            "name": "PHANTOM",
            "platform": "android-arm64-v8a",
            "packageId": EXPECTED_ANDROID_PKG,
            "minSdkVersion": 28,
            "targetSdkVersion": 35,
            "version": ver,
            "buildNumber": build_num,
            "buildId": build_id,
            "versionCode": build_num,
            "versionName": build_id,
            "sourceCommit": commit,
            "shortCommit": short,
            "refName": "release-packaging-reliability",
            "runId": "67890",
            "signingMode": "persistent-test-key",
            "inPlaceUpgradeEligible": True,
            "signerCount": 1,
            "signerCertSha256": "a" * 64,
            "apkSignatureSchemes": {"v1": False, "v2": False, "v3": True},
            "automatedChecks": "passed",
            "file": apk_name,
            "bytes": apk_path.stat().st_size,
            "sha256": ah,
            "hardwareVerified": False,
        }

        # 1. v3-only PASS (Android minSdk 28 default verified scheme)
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(base_and_meta, indent=2), encoding="utf-8")
        verify_android_dist(adir, expected_version=ver, expected_commit=commit, expected_build_number=build_num)

        # 2. v2-only PASS
        v2_only = dict(base_and_meta, apkSignatureSchemes={"v1": False, "v2": True, "v3": False})
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(v2_only, indent=2), encoding="utf-8")
        (adir / "signer.txt").write_text(signer_report(v2_only["apkSignatureSchemes"]), encoding="utf-8")
        verify_android_dist(adir, expected_version=ver, expected_commit=commit, expected_build_number=build_num)

        # 3. v1-only FAIL
        v1_only = dict(base_and_meta, apkSignatureSchemes={"v1": True, "v2": False, "v3": False})
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(v1_only), encoding="utf-8")
        (adir / "signer.txt").write_text(signer_report(v1_only["apkSignatureSchemes"]), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "v2 or v3")

        # 4. all-false FAIL
        all_false = dict(base_and_meta, apkSignatureSchemes={"v1": False, "v2": False, "v3": False})
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(all_false), encoding="utf-8")
        (adir / "signer.txt").write_text(signer_report(all_false["apkSignatureSchemes"]), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "v2 or v3")

        # Honest report flags must agree with JSON, not only contain a modern scheme.
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(base_and_meta), encoding="utf-8")
        for alternate in (v1_only, all_false, v2_only):
            (adir / "signer.txt").write_text(signer_report(alternate["apkSignatureSchemes"]), encoding="utf-8")
            _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "scheme flags do not match")
        for label in ("v1", "v2", "v3"):
            prefix = f"Verified using {label} scheme"
            line = next(line for line in valid_signer.splitlines() if line.startswith(prefix))
            # Missing, ambiguous, malformed and non-anchored evidence fail closed.
            for bad_report in (
                valid_signer.replace(line + "\n", ""),
                valid_signer.replace(line, line + "\n" + line),
                valid_signer.replace(line, line + "\n" + line.replace(": ", ": INVALID-")),
                valid_signer.replace(line, "prefixed " + line),
                valid_signer.replace(line, line + " trailing text"),
            ):
                (adir / "signer.txt").write_text(bad_report, encoding="utf-8")
                _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), f"valid {label} scheme line")
        (adir / "signer.txt").write_text(valid_signer, encoding="utf-8")

        # Reject inconsistent inPlaceUpgradeEligible vs fresh-install-only
        bad_sig_mode = dict(base_and_meta, signingMode="fresh-install-only", inPlaceUpgradeEligible=True)
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(bad_sig_mode), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "inPlaceUpgradeEligible")

        # Reject multi-signer APK
        (adir / "PHANTOM-Android-build.json").write_text(json.dumps(base_and_meta), encoding="utf-8")
        (adir / "signer.txt").write_text(valid_signer.replace("Number of signers: 1", "Number of signers: 2"), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "Number of signers: 1")
        (adir / "signer.txt").write_text(valid_signer.replace("Number of signers: 1\n", "Number of signers: 1\nNumber of signers: 2\n"), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "Number of signers: 1")
        (adir / "signer.txt").write_text(valid_signer, encoding="utf-8")

        # Reject certificate digest mismatch between signer.txt and JSON
        (adir / "signer.txt").write_text(valid_signer.replace("a" * 64, "b" * 64), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "certificate SHA-256 digest")
        (adir / "signer.txt").write_text(valid_signer + f"Signer #1 certificate SHA-256 digest: {'b' * 64}\n", encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "certificate SHA-256 digest")
        (adir / "signer.txt").write_text(valid_signer, encoding="utf-8")

        # Reject wrong SDK in badging.txt
        (adir / "badging.txt").write_text(valid_badging.replace("targetSdkVersion:'35'", "targetSdkVersion:'34'"), encoding="utf-8")
        _assert_raises(lambda: verify_android_dist(adir, ver, commit, build_num), "targetSdkVersion:'35'")
        (adir / "badging.txt").write_text(valid_badging, encoding="utf-8")

        # Dedicated compatibility package: prove opt-in ABI checks without weakening ARM64 defaults.
        arm_dir = root / "android-armv7"
        arm_dir.mkdir()
        arm_name = f"PHANTOM-{ver}-{build_num}-armeabi-v7a.apk"
        arm_apk = arm_dir / arm_name
        arm_module = "lib/armeabi-v7a/libdjfila_studio_armeabi-v7a.so"
        elf32 = bytearray(52)
        elf32[:6] = b"\x7fELF\x01\x01"
        elf32[18:20] = (40).to_bytes(2, "little")
        def arm_fixture(entries):
            with zipfile.ZipFile(arm_apk, "w") as z:
                for name, data in entries:
                    z.writestr(name, data)
            digest = sha256_file(arm_apk)
            (arm_dir / f"{arm_name}.sha256").write_text(f"{digest}  {arm_name}\n", encoding="ascii")
            meta = dict(base_and_meta, platform="android-armeabi-v7a", file=arm_name,
                        bytes=arm_apk.stat().st_size, sha256=digest)
            (arm_dir / "PHANTOM-Android-build.json").write_text(json.dumps(meta), encoding="utf-8")
        (arm_dir / "signer.txt").write_text(valid_signer, encoding="utf-8")
        (arm_dir / "badging.txt").write_text(valid_badging + "native-code: 'armeabi-v7a'\n", encoding="utf-8")
        (arm_dir / "manifest.txt").write_text("android:allowBackup\n", encoding="utf-8")
        arm_fixture([(arm_module, elf32)])
        verify_android_dist(arm_dir, ver, commit, build_num, "armeabi-v7a")
        _assert_raises(lambda: verify_android_dist(arm_dir, ver, commit, build_num), "Unexpected Android platform")
        arm_fixture([(arm_module, elf32), ("lib/arm64-v8a/libforeign.so", elf32)])
        _assert_raises(lambda: verify_android_dist(arm_dir, ver, commit, build_num, "armeabi-v7a"), "Unexpected APK native ABI")
        elf32[4] = 2
        arm_fixture([(arm_module, elf32)])
        _assert_raises(lambda: verify_android_dist(arm_dir, ver, commit, build_num, "armeabi-v7a"), "Not a 32-bit ARM ELF")

    print("PASS: verify-release-packaging self-test (all positive and negative cases verified).")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify PHANTOM release packaging reliability invariants.")
    parser.add_argument("--self-test", action="store_true", help="Run deterministic unit self-tests.")
    parser.add_argument("--repo-root", type=pathlib.Path, default=pathlib.Path("."))
    parser.add_argument("--check-static", action="store_true", help="Verify static repo, installer, and workflow invariants.")
    parser.add_argument("--verify-windows-dist", type=pathlib.Path, help="Verify Windows dist directory.")
    parser.add_argument("--verify-android-dist", type=pathlib.Path, help="Verify Android dist directory.")
    parser.add_argument("--expect-android-abi", choices=("arm64-v8a", "armeabi-v7a"), default="arm64-v8a")
    parser.add_argument("--expect-commit", type=str, default=None)
    parser.add_argument("--expect-build-number", type=int, default=None)
    parser.add_argument("--require-installer", action="store_true")
    parser.add_argument("--mark-verified", action="store_true")
    args = parser.parse_args()

    try:
        ran_any = False
        if args.self_test:
            run_self_test()
            ran_any = True
        repo_root = args.repo_root.resolve()
        if args.check_static:
            check_static(repo_root)
            print("PASS: static release packaging, CI gating, and upgrade-preservation invariants verified.")
            ran_any = True
        if args.verify_windows_dist:
            ver = canonical_version(repo_root)
            meta = verify_windows_dist(
                args.verify_windows_dist.resolve(),
                expected_version=ver,
                expected_commit=args.expect_commit,
                expected_build_number=args.expect_build_number,
                require_installer=args.require_installer,
                mark_verified=args.mark_verified,
            )
            print(f"PASS: Windows dist verified ({meta['buildId']}, verified={meta['releaseCandidateVerified']}).")
            ran_any = True
        if args.verify_android_dist:
            ver = canonical_version(repo_root)
            meta = verify_android_dist(
                args.verify_android_dist.resolve(),
                expected_version=ver,
                expected_commit=args.expect_commit,
                expected_build_number=args.expect_build_number,
                expected_abi=args.expect_android_abi,
            )
            print(
                f"PASS: Android dist verified ({meta['buildId']}, signingMode={meta['signingMode']}, "
                f"inPlaceUpgradeEligible={meta['inPlaceUpgradeEligible']})."
            )
            ran_any = True
        if not ran_any:
            parser.print_help()
            return 2
    except PackagingError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

