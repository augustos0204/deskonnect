"""Prepare a WDK solution from a pinned Microsoft SimpleAudioSample checkout."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REVISION = "bc620750290b6bd463a8168ade5e54255ab9cac7"


def prepare(source, destination):
    revision = subprocess.check_output(["git", "-C", source, "rev-parse", "HEAD"], text=True).strip()
    if revision != REVISION:
        raise ValueError(f"Expected Windows-driver-samples revision {REVISION}")
    destination.mkdir(parents=True, exist_ok=False)
    sample = destination / "audio/simpleaudiosample"
    shutil.copytree(source / "audio/simpleaudiosample", sample)
    shutil.copy2(source / "LICENSE", destination)
    main = sample / "Source/Main"
    subprocess.run(["git", "apply", "--unidiff-zero", "--ignore-space-change", HERE / "wave-rt.patch"],
                   cwd=destination, env={**os.environ, "GIT_CEILING_DIRECTORIES": str(destination.parent)}, check=True)
    for name in ("DriverControl.inc", "AudioControl.h"):
        shutil.copy2(HERE / name, main)
    template = main / "SimpleAudioSample.inx"
    inf = template.read_text(encoding="utf-16")
    for before, after in [
        ("SimpleAudioSample", "DeskonnectAudio"), ("simpleaudiosample.sys", "deskonnectaudio.sys"),
        ("TODO-Set-Provider", "Deskonnect"), ("TODO-Set-Manufacturer", "Deskonnect"),
        ("TODO-Set-Copyright", "Deskonnect contributors and Microsoft Corporation"),
        ("Virtual Audio Device (WDM) - Simple Audio Sample", "Deskonnect Audio"),
        ("Internal Microphone Array - Front", "Deskonnect Microphone"),
        ("Simple Audio Sample Wave Microphone Array - Front", "Deskonnect Microphone"),
        ("Simple Audio Sample Topology Microphone Array - Front", "Deskonnect Microphone"),
        ("Simple Audio Sample Wave Speaker", "Deskonnect Speaker"),
        ("Simple Audio Sample Topology Speaker", "Deskonnect Speaker"),
    ]:
        inf = inf.replace(before, after)
    # These devices carry ordinary application audio and do not advertise DRM support.
    start, end = inf.index("[SignatureAttributes]"), inf.index("[Manufacturer]")
    inf = inf[:start] + inf[end:]
    association = 'HKR,EP\\0,%PKEY_AudioEndpoint_Association%,,%KSNODETYPE_ANY%'
    assert inf.count(association) == 2
    inf = inf.replace(association, association + '\nHKR,EP\\0,"{F3E80BEF-1723-4FF2-BCC4-7F83DC5E46D4},3",0x00010001,0x307')
    (main / "DeskonnectAudio.inx").write_text(inf, encoding="utf-16")
    template.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="new build directory")
    parser.add_argument("--source", type=Path, help="existing checkout at the pinned revision")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        source = args.source or Path(scratch) / "samples"
        if not args.source:
            subprocess.run(["git", "init", "-q", source], check=True)
            for command in (["sparse-checkout", "set", "audio/simpleaudiosample"],
                            ["fetch", "--depth=1", "--filter=blob:none", "https://github.com/microsoft/Windows-driver-samples.git", REVISION],
                            ["checkout", "--detach", "FETCH_HEAD"]):
                subprocess.run(["git", "-C", source, *command], check=True)
        prepare(source, args.destination.resolve())
