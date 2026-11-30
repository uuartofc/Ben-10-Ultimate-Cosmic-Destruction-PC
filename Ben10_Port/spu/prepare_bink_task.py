"""Lift the SPURS movie decoder supplied with the Ben 10 disc."""

import argparse
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("sdk_tools", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    sys.path.insert(0, str(args.sdk_tools))
    from build_spu_workloads import debase_includes, fnv1a64, img_size, write_registry
    from find_spu_functions import parse_elf

    image = args.elf.read_bytes()
    fingerprint = fnv1a64(image[:img_size(image)]) if image.startswith(b"\x7fELF") else None
    if fingerprint != 0xEC7B4506F3710AF8:
        parser.error("expected the decoded bink.spu.elf.sdat from the Ben 10 disc")
    elf = parse_elf(image)
    code_end = max(section["addr"] + section["size"] for section in elf["shs"]
                   if section["flags"] & 4)
    task = "ben10_bink"
    lifted = args.output / task
    subprocess.run([sys.executable, str(args.sdk_tools / "spu_lifter.py"),
                    "--auto-functions", str(args.elf), "--symbol-prefix", task + "_",
                    "--code-end", hex(code_end), "--return-entries", "--merge-chunks",
                    "--output", str(lifted)], check=True)
    for name in ("spu_recomp.c", "spu_recomp.h"):
        debase_includes(lifted / name)

    registry = argparse.Namespace(out=str(args.output / "ben10_bink_register.c"),
                                  register_fn="ben10_bink_register_all",
                                  title="Ben 10 Bink movie task", constructor=False)
    # The matrix job uses image 1. Each image needs its own LS branch table.
    write_registry(registry, [(task, task + "_", fingerprint, elf["entry"])],
                   {}, image_ids={task: 2})
    path = Path(registry.out)
    source = path.read_text(encoding="utf-8")
    path.write_text(source.replace("spu_workload_register_img(", "spu_workload_register_task_async("),
                    encoding="utf-8")


if __name__ == "__main__":
    main()
