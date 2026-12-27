#!/usr/bin/env python3
"""Builds ManimCpp-Windows-x64.msix, the package for the Microsoft Store, from a finished build.

    cmake --preset windows && cmake --build --preset release
    python packaging/windows/make_msix.py              # -> dist/ManimCpp-Windows-x64.msix

It packs the same folder the .zip holds (make_zip.py --keep-folder makes it, dist/ManimCpp; this script runs that when
the folder is not there), with AppxManifest.xml and the tiles (packaging/windows/msix/*.png, made by make_icon.py).
It needs makeappx.exe of the Windows SDK (Visual Studio's "Windows SDK", GitHub's Windows machines have it).

The package is not signed: the Store signs it when it is accepted, so no certificate is needed. Upload it in Partner
Center (https://partner.microsoft.com/dashboard) as the package of a submission. Its identity must be the one Partner
Center gives the app (Product identity: Package/Identity/Name, Package/Identity/Publisher,
Package/Properties/PublisherDisplayName). Give them with --name, --publisher and --publisher-name, or in the
environment as MSIX_NAME, MSIX_PUBLISHER and MSIX_PUBLISHER_NAME (the GitHub workflow takes them from the repository's
variables of the same names). Without them the package gets a stand-in identity, good for trying it here but not for
the Store.

Trying it on this computer, before uploading: an unsigned package can only be installed from its folder, with
Developer Mode on (Settings > System > For developers):
    python packaging/windows/make_msix.py --layout     # leaves the folder dist/msix
    Add-AppxPackage -Register dist\\msix\\AppxManifest.xml           (PowerShell; Remove-AppxPackage takes it away)
or sign it with a certificate of your own (--pfx, --password); its subject must be the publisher.

The version is VERSION of CMakeLists.txt with a 0 at the end (the Store keeps the fourth number for itself), or
--version. The Store refuses a first number of 0, and takes each version once: raise VERSION before uploading again.

The Start menu entry starts manimcpp-editor.exe (the editor without a console window, src/app/launcher_win.cpp).
In the package the program works in Documents\\ManimCpp, as installed with the installer (prepare_environment in
src/app/tasks.cpp), and "manimcpp" in a terminal starts it (an alias), working in the terminal's folder.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from xml.sax.saxutils import escape, quoteattr

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent

MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
         xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
         xmlns:uap3="http://schemas.microsoft.com/appx/manifest/uap/windows10/3"
         xmlns:desktop="http://schemas.microsoft.com/appx/manifest/desktop/windows10"
         xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap uap3 desktop rescap">
  <Identity Name={name} Publisher={publisher} Version={version} ProcessorArchitecture="x64" />
  <Properties>
    <DisplayName>ManimCpp</DisplayName>
    <PublisherDisplayName>{publisher_name}</PublisherDisplayName>
    <Logo>Assets\\StoreLogo.png</Logo>
    <Description>{description}</Description>
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.26100.0" />
  </Dependencies>
  <Resources>
    <Resource Language="en-us" />
  </Resources>
  <Applications>
    <Application Id="ManimCpp" Executable="manimcpp-editor.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="ManimCpp" Description={description_attr} BackgroundColor="transparent"
                          Square150x150Logo="Assets\\Square150x150Logo.png" Square44x44Logo="Assets\\Square44x44Logo.png">
        <uap:DefaultTile Wide310x150Logo="Assets\\Wide310x150Logo.png" Square71x71Logo="Assets\\SmallTile.png" />
      </uap:VisualElements>
      <Extensions>
        <uap3:Extension Category="windows.appExecutionAlias" Executable="manimcpp.exe" EntryPoint="Windows.FullTrustApplication">
          <uap3:AppExecutionAlias>
            <desktop:ExecutionAlias Alias="manimcpp.exe" />
          </uap3:AppExecutionAlias>
        </uap3:Extension>
      </Extensions>
    </Application>
  </Applications>
  <Capabilities>
    <rescap:Capability Name="runFullTrust" />
  </Capabilities>
</Package>
"""
DESCRIPTION = "Manim animations in an editor: open a Manim script, see it, change it, render it to video."


def find_makeappx(given):
    if given:
        return given if Path(given).exists() else None
    found = shutil.which("makeappx")
    if found:
        return found
    kits = os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)") + "/Windows Kits/10/bin"
    tools = glob.glob(kits + "/10.*/x64/makeappx.exe")
    return max(tools, key=lambda f: tuple(int(n) for n in Path(f).parents[1].name.split("."))) if tools else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=str(ROOT / "dist"), help="where the .msix is written (default: dist)")
    ap.add_argument("--folder", default="", help="the program's folder to pack (default: dist/ManimCpp, made by make_zip.py)")
    ap.add_argument("--ffmpeg", default="", help="passed to make_zip.py when it makes the folder")
    ap.add_argument("--name", default=os.environ.get("MSIX_NAME", ""), help="Package/Identity/Name from Partner Center")
    ap.add_argument("--publisher", default=os.environ.get("MSIX_PUBLISHER", ""), help="Package/Identity/Publisher (CN=...)")
    ap.add_argument("--publisher-name", default=os.environ.get("MSIX_PUBLISHER_NAME", ""), help="Package/Properties/PublisherDisplayName")
    ap.add_argument("--makeappx", default="", help="the Windows SDK's makeappx.exe, when it is not found by itself")
    ap.add_argument("--layout", action="store_true", help="keep the unpacked folder dist/msix (to try it with Add-AppxPackage -Register)")
    ap.add_argument("--version", default="", help="the package version x.y.z (default: VERSION of CMakeLists.txt)")
    ap.add_argument("--pfx", default="", help="sign with this certificate (to install it here; the Store needs no signature)")
    ap.add_argument("--password", default="", help="the password of --pfx")
    args = ap.parse_args()

    out = Path(args.out)
    folder = Path(args.folder) if args.folder else out / "ManimCpp"
    if not (folder / "manimcpp.exe").exists():
        if args.folder:
            sys.exit(f"{folder} has no manimcpp.exe")
        r = subprocess.run([sys.executable, str(HERE / "make_zip.py"), "--keep-folder", "--out", str(out)] +
                           (["--ffmpeg", args.ffmpeg] if args.ffmpeg else []))
        if r.returncode != 0 or not (folder / "manimcpp.exe").exists():
            sys.exit("the program's folder could not be made (make_zip.py)")
    makeappx = find_makeappx(args.makeappx)
    if not makeappx:
        sys.exit("makeappx.exe was not found: install the Windows SDK, or give it with --makeappx")

    version = re.fullmatch(r"([0-9]+)\.([0-9]+)\.([0-9]+)", args.version) if args.version else \
        re.search(r"project\(ManimCpp VERSION ([0-9]+)\.([0-9]+)\.([0-9]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if not version:
        sys.exit(f"--version {args.version}: give it as x.y.z")
    version = ".".join(str(int(n)) for n in version.groups()) + ".0"
    if version.startswith("0."):
        print(f"warning: version {version}: the Store refuses a package whose first number is 0 (raise VERSION to 1.0.0)")
    stand_in = not (args.name and args.publisher and args.publisher_name)
    name = args.name or "ManimCpp"
    publisher = args.publisher or "CN=ManimCpp"
    publisher_name = args.publisher_name or "ManimCpp"

    layout = out / "msix"
    if layout.exists():
        shutil.rmtree(layout)
    shutil.copytree(folder, layout)
    (layout / "READ ME.txt").unlink(missing_ok=True)  # (the download's: about the installer and the .zip)
    assets = layout / "Assets"
    assets.mkdir()
    for png in sorted((HERE / "msix").glob("*.png")):
        shutil.copyfile(png, assets / png.name)
    (layout / "AppxManifest.xml").write_text(MANIFEST.format(
        name=quoteattr(name), publisher=quoteattr(publisher), version=quoteattr(version), publisher_name=escape(publisher_name),
        description=escape(DESCRIPTION), description_attr=quoteattr(DESCRIPTION)), encoding="utf-8")

    package = out / "ManimCpp-Windows-x64.msix"
    package.unlink(missing_ok=True)
    r = subprocess.run([makeappx, "pack", "/o", "/h", "SHA256", "/d", str(layout), "/p", str(package)], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"makeappx failed:\n{r.stdout}{r.stderr}")
    if args.pfx:
        signtool = Path(makeappx).with_name("signtool.exe")
        r = subprocess.run([str(signtool), "sign", "/fd", "SHA256", "/f", args.pfx] + (["/p", args.password] if args.password else []) +
                           [str(package)], capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"signtool failed:\n{r.stdout}{r.stderr}")
    if not args.layout:
        shutil.rmtree(layout)

    files = sum(1 for f in folder.rglob("*") if f.is_file())
    print(f"{package}: {package.stat().st_size / 1e6:.0f} MB, {files} files, version {version}, {name} / {publisher}"
          f"{' (signed)' if args.pfx else ''}")
    if stand_in:
        print("note: a stand-in identity (no --name / --publisher / --publisher-name): fine for trying it here, the Store "
              "needs the ones Partner Center gives the app")


if __name__ == "__main__":
    main()
