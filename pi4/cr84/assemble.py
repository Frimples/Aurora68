# SPDX-License-Identifier: MPL-2.0
"""Assemble the tested CR84 image in a new file. Works offline with a local HCD."""
import argparse
from hashlib import sha256
from pathlib import Path
from urllib.request import urlopen

HERE = Path(__file__).resolve().parent
HCD = "51c45e77ddad91a19e96dc8fb75295b2087c279940df2634b23baf71b6dea42c"
IMAGE = "323136a1e7e921340fc831326affdee3972438a20d557bd1c81c92a9629111eb"
URL = ("https://raw.githubusercontent.com/RPi-Distro/bluez-firmware/"
       "6851250bf9d51ff50e3c5b2cf2111e2419d4335b/broadcom/BCM4345C0.hcd")
OFFSET = 6088160


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument("--hcd", type=Path, help="Local BCM4345C0.hcd")
    choice.add_argument("--fetch", action="store_true", help="Fetch the same HCD as tools/get-firmware.sh")
    parser.add_argument("--output", type=Path, default=HERE / "cr84.img")
    args = parser.parse_args()
    if args.fetch:
        with urlopen(URL, timeout=40) as response:
            blob = response.read(63807)
    else:
        blob = args.hcd.read_bytes()
    if sha256(blob).hexdigest() != HCD:
        raise SystemExit("Wrong BCM4345C0.hcd revision. No output written.")
    parts = (HERE / "cr84.parts").read_bytes()
    image = parts[:OFFSET] + blob + parts[OFFSET:]
    if sha256(image).hexdigest() != IMAGE:
        raise SystemExit("Image verification failed. No output written.")
    with args.output.open("xb") as dest:
        dest.write(image)
    print(IMAGE, args.output)


if __name__ == "__main__":
    try:
        main()
    except OSError as error:
        raise SystemExit(str(error)) from error
