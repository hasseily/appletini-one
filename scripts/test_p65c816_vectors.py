"""Run Multitini's instruction harness on the exact Appletini HDL with Verilator."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess

from p65c816_sources import SOURCES

ROOT = Path(__file__).resolve().parents[1]
PIN = "c5f9c8b32c7d9a207340df6960571bbda252c8fa"
REGISTERS = ("pc", "s", "p", "a", "x", "y", "dbr", "d", "pbr", "e")


def pinned_vector(vectors, path, oid):
    def matches(data):
        return hashlib.sha1(f"blob {len(data)}\0".encode() + data).hexdigest() == oid

    # Partial Git checkouts can have the exact file but no local blob.
    # Accept only bytes matching the pinned tree, including after CRLF conversion.
    if path.is_file():
        data = path.read_bytes()
        if matches(data):
            return data
        data = data.replace(b"\r\n", b"\n")
        if matches(data):
            return data
    data = subprocess.check_output(["git", "-C", str(vectors), "cat-file", "blob", oid])
    if not matches(data):
        raise ValueError(f"Vector file differs from {PIN}: {path}")
    return data


def pack_vectors(path, data, output, boundaries):
    records = json.loads(data)
    with output.open("wb") as stream:
        def words(*values):
            stream.write(struct.pack(f"<{len(values)}I", *values))

        def registers(state):
            words(*(state[name] for name in REGISTERS))

        def memory(pairs):
            words(len(pairs))
            for address, value in pairs:
                words(address, value)

        words(len(records), len(boundaries))
        for index, record in enumerate(records):
            boundary = boundaries.get(index)
            kind = 0
            if boundary:
                canonical = json.dumps(record, sort_keys=True, separators=(",", ":")).encode()
                if hashlib.sha256(canonical).hexdigest() != boundary["sha256"]:
                    raise ValueError(f"Changed boundary case in {path.name} at {index}")
                kind = 1 if boundary["kind"] == "extended_stack" else 2
            words(int(path.name[:2], 16), index, kind)
            registers(record["initial"])
            registers(record["final"])
            memory(record["initial"]["ram"])
            memory(record["final"]["ram"])
            words(len(record["cycles"]))
            if boundary:
                registers(boundary["wdc_final"])
                memory(boundary["wdc_final"]["ram"])
                memory(boundary["wdc_writes"])
    return len(records)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vectors", type=Path, default=ROOT / "build/moonshot-vectors")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/p65c816-step")
    parser.add_argument("--opcodes", nargs="+", type=lambda s: int(s, 16), default=range(256))
    parser.add_argument("--fold-address", action="store_true",
                        help="Offer each opcode fetch the byte that follows it")
    args = parser.parse_args()
    vectors = args.vectors.resolve()
    tree = subprocess.check_output(["git", "-C", str(vectors), "ls-tree", "-r", PIN, "v1"], text=True)
    blobs = {line.split("\t")[1]: line.split()[2] for line in tree.splitlines()}
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    model = build / "model"
    policy = json.loads((ROOT / "hdl/sim/p65c816_known_vectors.json").read_text())
    if policy["commit"] != PIN or len(policy["vectors"]) != 44:
        raise ValueError("Unexpected Multitini boundary policy")
    subprocess.run(["verilator", "--cc", "--exe", "--build", "--assert", "-j", "4", "-Wno-fatal",
                    "--public-flat-rw", "--top-module", "P65C816", "-GSPLIT_READ=1",
                    "--Mdir", str(model),
                    "-CFLAGS", "-std=c++20 -DVL_TIME_CONTEXT", *(str(ROOT / s) for s in SOURCES),
                    str(ROOT / "hdl/sim/p65c816_single_step.cpp")], check=True)

    total = known = 0
    packed = build / "vectors.bin"
    with (build / "results.log").open("w") as log:
        for opcode in args.opcodes:
            for mode in ("e", "n"):
                path = vectors / f"v1/{opcode:02x}.{mode}.json"
                oid = blobs[path.relative_to(vectors).as_posix()]
                data = pinned_vector(vectors, path, oid)
                boundaries = {b["index"]: b for b in policy["vectors"] if b["file"] == path.name}
                count = pack_vectors(path, data, packed, boundaries)
                result = subprocess.run([str(model / "VP65C816"), str(packed)] +
                                        (["--fold-address"] if args.fold_address else []), text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                log.write(path.name + "\n" + result.stdout)
                log.flush()
                if result.returncode:
                    raise RuntimeError(f"{path.name}: {result.stdout}")
                total += count
                known += len(boundaries)
    print(f"{total - known} exact matches, {known} documented WDC boundaries, {total} cases")


if __name__ == "__main__":
    main()
