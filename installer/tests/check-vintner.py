#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check a disk that text-mode Setup installed with Vintner Boot (docs/VINTNER_BOOT.md section 4.2).

Usage: check-vintner.py [--layout LAYOUT] ROOT BOOT_STORAGE ESP

ROOT, BOOT_STORAGE and ESP are the installed disk's root, boot storage and EFI system partitions, mounted read-only
from a stopped VM. The installed system must have started at least once to the logon screen or desktop, so that
generation 1 was blessed.

Checks: vintner-core and vintner-platform are installed and no stock loader package is; Setup's step ended well;
GRUB has no configuration, and WineExplorer's former GRUB files are not installed; the manifest (read with the installed static vintner binary) holds generation 1, GOOD,
for both firmwares, with the root and boot storage on its command line; the ESP holds Vintner's loader, also as the
removable path; when the system declares the Advanced Options variant, generation 1 has it on both firmwares; when
it declares its product name, both firmwares' titles carry it. Prints a one-line summary.

Generation 1 may be in either of Vintner's UEFI layouts (its schema/manifest.md, `layout`): the original one, a UKI per
entry in /EFI/Linux (`separate`), or `profiles` (its ADR-0004), one UKI in /EFI/vintner that /loader/entries/*.conf
point at. With --layout it must be in that one: Vintner falls back from `profiles` to `separate` with only a message
when the target's ukify is older than systemd 257.
"""
import filecmp
import glob
import hashlib
import json
import os
import re
import subprocess
import sys

STOCK_LOADERS = ["grub-pc", "grub-efi-amd64", "grub-efi-amd64-signed", "shim-signed", "systemd-boot"]


def fail(message):
    print(f"FAIL: {message}", file=sys.stderr)
    sys.exit(1)


def package_status(root, package):
    result = subprocess.run(["dpkg-query", f"--admindir={root}/var/lib/dpkg", "-W", "-f=${Status}", package],
                            capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else ""


def slot_value(slot_cfg, name):
    """The value of `set NAME="..."` in a slot.cfg, or None."""
    match = re.search(rf'^set {re.escape(name)}="(.*)"$', slot_cfg, re.M)
    return match.group(1) if match else None


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def in_profiles(image):
    """True for Vintner's `profiles` layout, False for the original one; any other layout is unknown here."""
    layout = image.get("layout") or ""
    if layout not in ("", "profiles"):
        fail(f"generation 1 has the unknown layout {layout!r}")
    return layout == "profiles"


def counted_file(directory, stem, suffix):
    """The one file STEM, with or without boot counters: vintner-os-1+3-0.efi (Vintner Boot's ADR-0003)."""
    files = sorted(glob.glob(f"{directory}/{glob.escape(stem)}{suffix}")
                   + glob.glob(f"{directory}/{glob.escape(stem)}+*{suffix}"))
    if len(files) != 1:
        fail(f"{stem!r} is not one {suffix} file in {directory}: {files!r}")
    return files[0]


def read_entry(path, expected_sha256):
    """The keys of a Type #1 boot entry, whose content must be what the manifest recorded."""
    if sha256(path) != expected_sha256:
        fail(f"{path} is not the entry the manifest records")
    with open(path, encoding="utf-8") as conf:
        pairs = [line.rstrip("\n").split(" ", 1) for line in conf if line.strip()]
    entry = {pair[0]: pair[1] if len(pair) == 2 else "" for pair in pairs}
    # not a general parser: the format allows repeated options and initrd lines, Vintner's entries have none
    if len(entry) != len(pairs):
        fail(f"{path} has a key twice")
    return entry


def check_profiles(storage, image):
    """The files of layout `profiles`: one UKI without a counter that holds the ordinary boot and every variant, and
    the counted entry that starts it. Returns the UKI's path and the ordinary entry."""
    uki = f"{storage}/EFI/vintner/vintner-os-1.efi"
    if not os.path.isfile(uki):
        fail("boot storage has no /EFI/vintner/vintner-os-1.efi")
    if sha256(uki) != image["uefi"].get("sha256"):
        fail("generation 1's UKI is not the one the manifest records")
    stray = glob.glob(f"{storage}/EFI/Linux/vintner-os-1[.+]*") + glob.glob(f"{storage}/EFI/Linux/vintner_variant-os-1-*")
    if stray:
        fail(f"layout profiles, but /EFI/Linux has files of generation 1: {sorted(stray)!r}")
    entry = read_entry(counted_file(f"{storage}/loader/entries", "vintner-os-1", ".conf"),
                       image["uefi"].get("conf_sha256"))
    if entry.get("efi") != "/EFI/vintner/vintner-os-1.efi" or "options" in entry:
        fail(f"generation 1's boot entry does not start its UKI's ordinary boot: {entry!r}")
    return uki, entry


def check_titles(root, storage, image, slot_cfg):
    """The menu names the product (installer/vintner/product.conf, Vintner Boot's docs/product.md), when the
    installed system declares it: generation 1's title on BIOS (slot.cfg) and UEFI (the UKI's .osrel) is
    "NAME (date)", and the Advanced Options variant's is "NAME (date): Advanced Options"."""
    try:
        with open(f"{root}/etc/vintner/product.conf", encoding="utf-8") as conf:
            names = [line.strip()[5:].strip() for line in conf if line.strip().startswith("name=")]
    except OSError:
        return ""
    if len(names) != 1:
        fail(f"/etc/vintner/product.conf has no single name: {names!r}")
    name = names[0]
    title = slot_value(slot_cfg, "vintner_title") or ""
    if not re.fullmatch(rf"{re.escape(name)} \(\d{{4}}-\d\d-\d\d\)", title):
        fail(f"generation 1's BIOS title is {title!r}, expected '{name} (date)'")
    if in_profiles(image):
        uki, entry = check_profiles(storage, image)   # the loader shows the entry's title, not the UKI's
        if entry.get("title") != title:
            fail(f"generation 1's boot entry has the title {entry.get('title')!r}, expected {title!r}")
    else:
        uki = counted_file(f"{storage}/EFI/Linux", image["uefi"].get("entry", ""), ".efi")
        if sha256(uki) != image["uefi"].get("sha256"):
            fail("generation 1's UKI is not the one the manifest records")
    with open(uki, "rb") as efi:
        data = efi.read()
    if f'PRETTY_NAME="{title}"\n'.encode() not in data and f"PRETTY_NAME={title}\n".encode() not in data:
        fail(f"generation 1's UKI does not carry PRETTY_NAME {title!r}")
    if os.path.exists(f"{root}/etc/vintner/variants.d/advanced.conf"):
        vtitle = slot_value(slot_cfg, "vintner_vtitle_advanced")
        if vtitle != f"{title}: Advanced Options":
            fail(f"the advanced variant's BIOS title is {vtitle!r}, expected '{title}: Advanced Options'")
    return f", title {title!r}"


def check_variant(root, storage, esp, image, cmdline, slot_cfg):
    """The Advanced Options variant (installer/vintner/advanced.conf, docs/VINTNER_BOOT.md section 4.3), when the
    installed system declares it: published with generation 1 for both firmwares, with its tokens after the
    generation's command line. Vintner Boot's docs/variants.md and schema/manifest.md (V1) give the layout."""
    if not os.path.exists(f"{root}/etc/vintner/variants.d/advanced.conf"):
        return ""
    found = [v for v in image.get("variants") or [] if v.get("id") == "advanced"]
    if not found:
        fail(f"generation 1 has no advanced variant: {image.get('variants')!r}")
    variant = found[0]
    expected = f"{cmdline} wexmode=menu vintner.variant=advanced"
    if variant.get("cmdline") != expected:
        fail(f"the advanced variant's command line is {variant.get('cmdline')!r}, expected {expected!r}")
    # the UKIs live on boot storage, an XBOOTLDR partition, where systemd-boot also looks; the ESP has the loader only
    if in_profiles(image):
        path = f"{storage}/loader/entries/vintner_variant-os-1-advanced.conf"
        if not os.path.isfile(path):
            fail("boot storage has no boot entry for the advanced variant")
        entry = read_entry(path, variant.get("conf_sha256"))
        want = {"efi": "/EFI/vintner/vintner-os-1.efi", "options": f"@{variant.get('profile')}"}
        if {key: entry.get(key) for key in want} != want:
            fail(f"the advanced variant's boot entry is {entry!r}, expected {want!r}")
        vtitle = slot_value(slot_cfg, "vintner_vtitle_advanced")
        if entry.get("title") != vtitle:
            fail(f"the advanced variant's titles differ: {entry.get('title')!r} on UEFI, {vtitle!r} on BIOS")
        with open(check_profiles(storage, image)[0], "rb") as efi:
            if expected.encode() not in efi.read():
                fail("generation 1's UKI has no profile with the advanced variant's command line")
    else:
        entry = (variant.get("uefi") or {}).get("entry", "")
        if entry != "vintner_variant-os-1-advanced" or not os.path.isfile(f"{storage}/EFI/Linux/{entry}.efi"):
            fail(f"boot storage has no UKI for the advanced variant ({entry!r})")
        if sha256(f"{storage}/EFI/Linux/{entry}.efi") != variant["uefi"].get("sha256"):
            fail("the advanced variant's UKI is not the one the manifest records")
    for line in ('set vintner_variants="advanced"', f'set vintner_vcmdline_advanced="{expected}"'):
        if line not in slot_cfg.splitlines():
            fail(f"generation 1's slot.cfg lacks {line!r}")
    return f", variant {variant.get('title')!r}"


def main():
    args = sys.argv[1:]
    secure_boot = "--secure-boot" in args   # installed with Secure Boot on (needs sbverify, package sbsigntool)
    args = [arg for arg in args if arg != "--secure-boot"]
    required = None
    if args[:1] == ["--layout"]:
        required, args = "".join(args[1:2]), args[2:]
    if len(args) != 3 or required not in (None, "profiles", "separate"):
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    root, storage, esp = args

    for package in ("vintner-core", "vintner-platform"):
        if package_status(root, package) != "install ok installed":
            fail(f"{package} is not installed")
    for package in STOCK_LOADERS:
        if package_status(root, package) == "install ok installed":
            fail(f"the stock loader {package} is still installed")

    log_path = f"{root}/var/log/vintner-install.log"
    try:
        with open(log_path, errors="replace") as log:
            log_text = log.read()
    except OSError:
        fail(f"no {log_path}")
    if "\n=== done" not in log_text:
        fail(f"Setup's Vintner step did not end well; see {log_path}")
    if os.path.exists(f"{root}/boot/grub/grub.cfg"):
        fail("GRUB has a configuration on a Vintner install")
    for left in ("etc/default/grub.d/wineexplorer.cfg", "etc/grub.d/11_wineexplorer_advanced"):   # removed 2026-11-11
        if os.path.lexists(f"{root}/{left}"):
            fail(f"WineExplorer's GRUB file /{left} is installed")

    shown = subprocess.run([f"{root}/usr/sbin/vintner", "manifest", "show", "--state-dir", f"{storage}/vintner/state"],
                           capture_output=True, text=True)
    if shown.returncode != 0:
        fail(f"vintner manifest show failed: {shown.stderr.strip()}")
    manifest = json.loads(shown.stdout)
    if manifest.get("firmware") != "both":
        fail(f"manifest firmware is {manifest.get('firmware')!r}, expected both")
    images = manifest.get("images") or []
    first = [image for image in images if image.get("generation") == 1]
    if not first:
        fail(f"no generation 1 in the manifest: {[image.get('generation') for image in images]}")
    image = first[0]
    if image.get("state") != "GOOD":
        fail(f"generation 1 is {image.get('state')}, expected GOOD")
    cmdline = image.get("cmdline", "")
    bs_partuuid = manifest.get("boot_storage", {}).get("partuuid", "")
    root_uuid = manifest.get("root", {}).get("uuid", "")
    if f"vintner.bootstorage=PARTUUID={bs_partuuid}" not in cmdline or f"root=UUID={root_uuid}" not in cmdline:
        fail(f"generation 1's command line lacks the root or boot storage: {cmdline!r}")
    if not image.get("uefi") or not image.get("bios"):
        fail("generation 1 is not published for both firmwares")

    try:
        with open(f"{storage}{image['bios']['dir']}/slot.cfg", encoding="utf-8") as slot:
            slot_cfg = slot.read()
    except (KeyError, OSError) as error:
        fail(f"no slot.cfg for generation 1: {error}")
    layout = "profiles" if in_profiles(image) else "separate"
    if required not in (None, layout):
        fail(f"generation 1 is in the layout {layout}, expected {required}; see {log_path}")
    if layout == "profiles":
        check_profiles(storage, image)   # also on a system that declares no variant and no product name
    variant = check_variant(root, storage, esp, image, cmdline, slot_cfg)
    variant += check_titles(root, storage, image, slot_cfg)

    payloads = f"{root}/usr/lib/vintner/payloads/uefi"
    if secure_boot:
        # tier B: the firmware starts Debian's shim, and shim starts our loader, signed on the machine, under GRUB's name
        for path, payload in (("EFI/vintner/shimx64.efi", "shimx64.efi"), ("EFI/BOOT/BOOTX64.EFI", "shimx64.efi"),
                              ("EFI/vintner/mmx64.efi", "mmx64.efi"), ("EFI/BOOT/mmx64.efi", "mmx64.efi")):
            if not os.path.isfile(f"{esp}/{path}") or not filecmp.cmp(f"{esp}/{path}", f"{payloads}/{payload}", shallow=False):
                fail(f"the ESP's {path} is not Vintner's {payload}")
        for path in ("EFI/vintner/grubx64.efi", "EFI/BOOT/grubx64.efi"):
            verify = subprocess.run(["sbverify", "--cert", f"{root}/etc/vintner/secureboot/cert.pem", f"{esp}/{path}"],
                                    capture_output=True, text=True)
            if verify.returncode:
                fail(f"the ESP's {path} is not signed with the machine's key: {(verify.stdout + verify.stderr).strip()}")
        key = os.stat(f"{root}/etc/vintner/secureboot/key.pem")
        if key.st_uid or key.st_mode & 0o077:
            fail(f"the machine's signing key can be read by others: uid {key.st_uid}, mode {key.st_mode & 0o7777:o}")
    else:
        for path in ("EFI/vintner/systemd-bootx64.efi", "EFI/BOOT/BOOTX64.EFI"):
            if not os.path.isfile(f"{esp}/{path}") or not filecmp.cmp(f"{esp}/{path}", f"{payloads}/systemd-bootx64.efi", shallow=False):
                fail(f"the ESP's {path} is not Vintner's loader")
    if os.path.exists(f"{esp}/EFI/debian"):
        fail("the ESP still has Debian's loader directory")

    print(f"vintner: generation 1 GOOD ({image.get('kernel', {}).get('abi')}), "
          f"{len(images)} image(s), layout {layout}, cmdline {cmdline!r}{variant}")


if __name__ == "__main__":
    main()
