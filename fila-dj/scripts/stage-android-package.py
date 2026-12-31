#!/usr/bin/env python3
"""Overlay PHANTOM's package after androiddeployqt --aux-mode (which skips custom sources)."""
import pathlib
import shutil
import sys
import xml.etree.ElementTree as ET

source, staged = map(pathlib.Path, sys.argv[1:3])
ns = "{http://schemas.android.com/apk/res/android}"
ET.register_namespace("android", ns[1:-1])
generated = ET.parse(staged / "AndroidManifest.xml")
custom = ET.parse(source / "AndroidManifest.xml")
# Preserve the concrete metadata produced by androiddeployqt, including the
# native entry library and the mapped version. Do not substitute placeholder XML.
base, product = generated.getroot(), custom.getroot()
base_app, app = base.find("application"), product.find("application")
base_activity, activity = base_app.find("activity"), app.find("activity")
for name in ("package", ns + "versionCode", ns + "versionName"):
    assert base.get(name), f"Missing generated manifest {name}"
    product.set(name, base.get(name))
for meta in base_activity.findall("meta-data"):
    name = meta.get(ns + "name")
    old = next((x for x in activity.findall("meta-data") if x.get(ns + "name") == name), None)
    if old is not None:
        activity.remove(old)
    activity.append(meta)
native = next(x for x in activity.findall("meta-data") if x.get(ns + "name") == "android.app.lib_name")
assert native.get(ns + "value") == "djfila_studio", "Missing native Qt entry library"
for name in ("supports-screens",):
    elem = base.find(name)
    if elem is not None and product.find(name) is None:
        product.insert(0, elem)
# Keep PHANTOM's intentional capability/permission set, plus Qt-required
# Bluetooth permission for existing audio device discovery.
for elem in base.findall("uses-permission"):
    if elem.get(ns + "name") == "android.permission.BLUETOOTH":
        if not any(x.get(ns + "name") == elem.get(ns + "name") for x in product.findall("uses-permission")):
            product.insert(0, elem)
for dirname in ("src", "res"):
    shutil.copytree(source / dirname, staged / dirname, dirs_exist_ok=True)
custom.write(staged / "AndroidManifest.xml", encoding="utf-8", xml_declaration=True)
for cls in ("PhantomActivity", "PhantomBridge", "PhantomMidiBridge", "PhantomFileProvider"):
    assert (staged / "src/org/filadj/studio" / (cls + ".java")).is_file(), cls
print("PHANTOM Java bridges, artwork, manifest and Qt entry metadata staged.")
