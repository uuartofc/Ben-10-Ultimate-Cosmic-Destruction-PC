#!/usr/bin/env python3
"""Inventário somente de leitura de um port Windows e dos dados PS3."""

import argparse
import csv
import hashlib
import math
import os
import stat
import string
import struct
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path


SAMPLE_SIZE = 64 * 1024
BLOCK_SIZE = 4 * 1024 * 1024
HASH_EXTENSIONS = {".exe", ".dll", ".sys", ".elf", ".self", ".prx", ".sprx"}
MIDDLEWARE_MARKERS = {
    "Unreal": ("Unreal", "Unreal Engine", "UnrealEd"),
    "Gamebryo": ("Gamebryo", "NetImmerse"),
    "Havok": ("Havok", "hkPackfile"),
    "FMOD": ("FMOD", "fmodex"),
    "Bink": ("Bink", "BinkOpen", "BinkDoFrame"),
    "Scaleform": ("Scaleform", "GFxPlayer"),
    "Phyre": ("Phyre", "PhyreEngine"),
    "Vicious": ("Vicious Engine", "ViciousEngine", "Vicious Cycle"),
    "Papaya": ("Papaya Studio", "Papaya V8", "Papaya Engine"),
    "Wwise": ("Wwise", "AkSoundEngine"),
}
ENCODINGS = ("ascii", "utf-16le", "utf-16be")
WORD_CHARACTERS = {
    encoding: {character.encode(encoding) for character in string.ascii_lowercase + string.digits}
    for encoding in ENCODINGS
}
MARKERS = {
    (family, token, encoding): token.lower().encode(encoding)
    for family, tokens in MIDDLEWARE_MARKERS.items()
    for token in tokens
    for encoding in ENCODINGS
}
# Mantém também os caracteres anteriores e posteriores à string em UTF-16.
MARKER_OVERLAP = max(map(len, MARKERS.values())) + 3


@dataclass(frozen=True)
class FileFormat:
    name: str
    endian: str = "indeterminada"
    arch: str = "-"
    detail: str = ""
    executable: bool = False


SIGNATURES = (
    (b"\0PSF", "PSF/SFO", "little-endian"),
    (b"NPD\0", "NPD (SDAT/EDAT)", "big-endian"),
    (b"FEV1", "FEV1", "indeterminada"),
    (b"vaps", "assinatura vaps", "indeterminada"),
    (b"\x1b\xad\xba\xbe", "assinatura 1B AD BA BE", "indeterminada"),
    (b"PS3LICDA", "PS3LICDA", "indeterminada"),
    (b"\xdc\xa2\x4d\x00", "TRP", "big-endian"),
    (b"\x89PNG\r\n\x1a\n", "PNG", "big-endian"),
    (b"\xff\xd8\xff", "JPEG", "big-endian"),
    (b"DDS ", "DDS", "little-endian"),
    (b"OggS", "Ogg", "little-endian"),
    (b"RIFF", "RIFF", "little-endian"),
    (b"RIFX", "RIFX", "big-endian"),
    (b"PK\x03\x04", "ZIP", "little-endian"),
    (b"PK\x05\x06", "ZIP", "little-endian"),
    (b"7z\xbc\xaf\x27\x1c", "7z", "little-endian"),
    (b"Rar!\x1a\x07\x01\0", "RAR5", "little-endian"),
    (b"Rar!\x1a\x07\0", "RAR4", "little-endian"),
    (b"\x1f\x8b\x08", "gzip (DEFLATE)", "little-endian"),
    (b"\xfd7zXZ\0", "XZ", "little-endian"),
    (b"\x04\x22\x4d\x18", "LZ4 Frame", "little-endian"),
    (b"\x02\x21\x4c\x18", "LZ4 Legacy Frame", "little-endian"),
    (b"\x28\xb5\x2f\xfd", "Zstandard", "little-endian"),
)


@dataclass
class FileRecord:
    root: str
    path: str
    size: int
    prefix: str
    format: FileFormat
    samples: str
    sha1: str
    markers: dict
    metadata: dict


def read_at(stream, offset, length):
    stream.seek(offset)
    return stream.read(length)


def classify_elf(header):
    widths = {1: (32, 52), 2: (64, 64)}
    orders = {1: ("<", "little-endian"), 2: (">", "big-endian")}
    if len(header) < 16 or header[4] not in widths or header[5] not in orders:
        return FileFormat("ELF", detail="Classe ou EI_DATA inválidos", executable=True)
    bits, length = widths[header[4]]
    order, endian = orders[header[5]]
    if len(header) < length:
        return FileFormat(f"ELF{bits}", endian, detail="Cabeçalho truncado", executable=True)
    machine = struct.unpack_from(order + "H", header, 18)[0]
    arch = {3: "x86", 20: "PowerPC", 21: "PowerPC64", 23: "SPU",
            40: "ARM", 62: "x86-64", 183: "AArch64"}.get(machine, f"e_machine={machine:#x}")
    return FileFormat(f"ELF{bits}", endian, arch, f"EI_OSABI={header[7]:#04x}", True)


def classify_pe(stream, header, size):
    if len(header) < 64:
        return FileFormat("MZ", detail="Cabeçalho DOS truncado")
    offset = struct.unpack_from("<I", header, 0x3C)[0]
    if not 64 <= offset <= size - 24:
        return FileFormat("MZ", detail="Sem offset PE válido")
    coff = read_at(stream, offset, 24)
    if not coff.startswith(b"PE\0\0") or len(coff) != 24:
        return FileFormat("MZ", detail="Sem assinatura PE no offset do cabeçalho")
    machine, optional_size, flags = struct.unpack_from("<H14xHH", coff, 4)
    arch = {0x014C: "x86", 0x8664: "x86-64", 0xAA64: "AArch64"}.get(
        machine, f"Machine={machine:#06x}"
    )
    optional = read_at(stream, offset + 24, min(240, optional_size))
    optional_magic = int.from_bytes(optional[:2], "little")
    pe_name, directory_offset = {0x10B: ("PE32", 96), 0x20B: ("PE32+", 112)}.get(
        optional_magic, ("PE", 0)
    )
    detail = f"PE signature @{offset:#x}"
    if not directory_offset or len(optional) < directory_offset or offset + 24 + optional_size > size:
        detail += ", cabeçalho opcional incompleto ou desconhecido"
    elif len(optional) >= directory_offset + 15 * 8:
        directory_count = struct.unpack_from("<I", optional, directory_offset - 4)[0]
        cli_rva, cli_size = struct.unpack_from("<II", optional, directory_offset + 14 * 8)
        if directory_count > 14 and cli_rva and cli_size:
            detail += ", cabeçalho CLR"
    if flags & 0x2000:
        pe_name += " (DLL)"
    return FileFormat(pe_name, "little-endian", arch, detail, True)


def classify_file(stream, header, size, path):
    if header.startswith(b"\x7fELF"):
        return classify_elf(header)
    if header.startswith(b"MZ"):
        return classify_pe(stream, header, size)
    if header.startswith(b"SCE\0"):
        if len(header) < 32:
            return FileFormat("SCE", "big-endian", detail="Cabeçalho truncado", executable=True)
        sce_type = struct.unpack_from(">H", header, 0x0A)[0]
        if sce_type != 1:
            return FileFormat("SCE", "big-endian", detail=f"Tipo SCE={sce_type:#x}")
        if len(header) >= 0x70:
            elf_offset = struct.unpack_from(">Q", header, 0x30)[0]
            if 0x70 <= elf_offset <= size - 52:
                inner = read_at(stream, elf_offset, 64)
                if inner.startswith(b"\x7fELF"):
                    elf = classify_elf(inner)
                    detail = f"{elf.name} {elf.endian} @{elf_offset:#x}, {elf.detail}"
                    return FileFormat("SELF", "big-endian", elf.arch, detail, True)
        return FileFormat("SELF", "big-endian", detail="ELF interno indeterminado", executable=True)

    magic = header[:4]
    if magic == b"NPD\0" and len(header) >= 0x90:
        version = struct.unpack_from(">I", header, 4)[0]
        flags, block_size, payload_size = struct.unpack_from(">IIQ", header, 0x80)
        return FileFormat(
            "NPD (SDAT/EDAT)", "big-endian",
            detail=f"versão={version}, flags={flags:#010x}, bloco={block_size}, tamanho declarado={payload_size}"
        )
    if magic in {b"FSB1", b"FSB2", b"FSB3", b"FSB4", b"FSB5"}:
        return FileFormat(f"FMOD {magic.decode('ascii')}", "little-endian")
    if len(magic) == 4 and (
        (magic[:3] == b"BIK" and magic[3] in b"bfghik")
        or (magic[:3] == b"KB2" and magic[3] in b"adfghijk")
    ):
        return FileFormat(f"Bink ({magic.decode('ascii')})", "little-endian")
    for signature, name, endian in SIGNATURES:
        if header.startswith(signature):
            return FileFormat(name, endian)
    if len(header) >= 4 and header[:3] == b"BZh" and header[3] in b"123456789":
        return FileFormat("bzip2", "fluxo de bits")
    if len(header) >= 8:
        cmf = header[0]
        if (cmf & 0x0F) == 8 and (cmf >> 4) <= 7 and int.from_bytes(header[:2], "big") % 31 == 0:
            return FileFormat("candidato zlib", detail="CMF/FLG compatíveis no offset 0")
    if path.suffix.lower() == ".lzma" and len(header) >= 13 and header[0] < 225:
        return FileFormat("candidato LZMA-alone", "little-endian", detail="Extensão e propriedades plausíveis")
    return FileFormat("desconhecido" if header else "vazio")


def read_sfo(stream, size, issues, path):
    if not 20 <= size <= 1024 * 1024:
        issues.append(f"{path}: tamanho PSF fora do limite de leitura")
        return {}
    data = read_at(stream, 0, size)
    if len(data) != size:
        issues.append(f"{path}: leitura PSF incompleta")
        return {}
    version, keys, values, count = struct.unpack_from("<4I", data, 4)
    if version != 0x101 or not 20 + count * 16 <= keys <= values <= size:
        issues.append(f"{path}: versão ou tabelas PSF inválidas")
        return {}

    metadata = {}
    for index in range(count):
        key_off, kind, length, capacity, value_off = struct.unpack_from("<HHIII", data, 20 + index * 16)
        key_start = keys + key_off
        key_end = data.find(b"\0", key_start, values)
        value_start = values + value_off
        if key_end < 0 or length > capacity or value_start + capacity > size:
            issues.append(f"{path}: entrada PSF {index} fora das tabelas")
            continue
        key = data[key_start:key_end]
        if key in {b"TITLE", b"TITLE_ID", b"APP_VER", b"CATEGORY"} and kind in {0x0004, 0x0204}:
            value = data[value_start:value_start + length].split(b"\0", 1)[0]
            metadata[key.decode("ascii")] = value.decode("utf-8", errors="replace")
    return metadata


def entropy(data):
    if not data:
        return 0.0
    probabilities = (count / len(data) for count in Counter(data).values())
    return -sum(p * math.log2(p) for p in probabilities) or 0.0


def find_markers(data, offset, size, matches):
    lower_data = data.lower()
    for marker, needle in MARKERS.items():
        if marker in matches:
            continue
        encoding = marker[2]
        width = 1 if encoding == "ascii" else 2
        word_chars = WORD_CHARACTERS[encoding]
        index = lower_data.find(needle)
        while index >= 0:
            end = index + len(needle)
            has_left = index >= width or offset == 0
            has_right = end + width <= len(data) or offset + len(data) == size
            left = lower_data[max(0, index - width):index]
            right = lower_data[end:end + width]
            if has_left and has_right and left not in word_chars and right not in word_chars:
                matches[marker] = offset + index
                break
            index = lower_data.find(needle, index + 1)


def inventory_file(root_id, path, relative_path, issues):
    with path.open("rb") as stream:
        before = os.fstat(stream.fileno())
        size = before.st_size
        head = stream.read(256)
        file_format = classify_file(stream, head, size, path)
        metadata = read_sfo(stream, size, issues, path) if file_format.name == "PSF/SFO" else {}
        is_binary = (
            file_format.executable or path.suffix.lower() in HASH_EXTENSIONS
            or path.name.lower() == "eboot.bin"
        )
        windows = [(0, size)] if size <= 3 * SAMPLE_SIZE else [
            (offset, SAMPLE_SIZE) for offset in (0, (size - SAMPLE_SIZE) // 2, size - SAMPLE_SIZE)
        ]
        sample_rows = []
        matches = {}
        for offset, length in windows:
            data = read_at(stream, offset, length)
            sample_rows.append(f"{offset:#x}/{len(data)}/{entropy(data):.3f}")
            if not is_binary:
                find_markers(data, offset, size, matches)

        sha1 = "-" if is_binary else ""
        if is_binary:
            digest = hashlib.sha1(usedforsecurity=False)
            stream.seek(0)
            overlap = b""
            offset = 0
            while offset < size:
                block = stream.read(min(BLOCK_SIZE, size - offset))
                if not block:
                    break
                digest.update(block)
                find_markers(overlap + block, offset - len(overlap), size, matches)
                overlap = block[-MARKER_OVERLAP:]
                offset += len(block)
            if offset == size:
                sha1 = digest.hexdigest()
            else:
                issues.append(f"{path}: leitura interrompida antes de calcular o SHA-1")

        after = os.fstat(stream.fileno())
        if (size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            issues.append(f"{path}: arquivo alterado durante a leitura")
            sha1 = "-" if is_binary else ""

    return FileRecord(root_id, relative_path, size, head[:32].hex(" "), file_format,
                      " ".join(sample_rows), sha1, matches, metadata)


def walk_files(root, issues):
    def on_error(error):
        issues.append(str(error))

    junction_tag = getattr(stat, "IO_REPARSE_TAG_MOUNT_POINT", -1)
    for directory, subdirs, names in os.walk(root, onerror=on_error):
        kept = []
        for name in sorted(subdirs):
            if name.lower() == ".git":
                continue
            child = Path(directory, name)
            try:
                info = child.lstat()
                if stat.S_ISDIR(info.st_mode) and getattr(info, "st_reparse_tag", 0) != junction_tag:
                    kept.append(name)
            except OSError as error:
                on_error(error)
        subdirs[:] = kept
        for name in sorted(names):
            if name.lower() != ".git":
                yield Path(directory, name)


def inventory_root(root_id, root, output, issues):
    paths = (root,) if root.is_file() else walk_files(root, issues)
    for path in paths:
        if path == output:
            continue
        try:
            if not stat.S_ISREG(path.lstat().st_mode):
                continue
            relative_path = path.name if path == root else path.relative_to(root).as_posix()
            yield inventory_file(root_id, path, relative_path, issues)
        except OSError as error:
            issues.append(f"{path}: {error}")


def write_report(stream, roots, files, issues):
    def section(name, columns):
        print(f"\n[{name}]", file=stream)
        table.writerow(columns)

    table = csv.writer(stream, delimiter="\t", lineterminator="\n")
    print("INVENTÁRIO FASE 0", file=stream)
    print("Ordem de bytes se refere ao cabeçalho identificado. Assinaturas não validam o payload.", file=stream)
    print("Entropia de Shannon em bits/byte, por janela offset/bytes/entropia.", file=stream)
    print("Arquivos até 192 KiB medidos por inteiro. Demais arquivos amostrados em 64 KiB no início, meio e fim.", file=stream)
    print("Strings ASCII e UTF-16 LE/BE no arquivo inteiro para binários com SHA-1 e nas janelas para os demais.", file=stream)
    print("Strings com limites de palavra são pistas. Entropia alta também ocorre em dados já codificados.", file=stream)
    print("A recursão ignora .git, links simbólicos e junções.", file=stream)

    section("RAÍZES", ("raiz", "caminho"))
    table.writerows(roots)
    print(f"\n{len(files)} arquivos inventariados | {len(issues)} ocorrências de leitura", file=stream)

    section("RESUMO", ("raiz", "extensão", "formato", "endian", "arquivos", "bytes total",
                       "bytes mínimo", "bytes máximo", "prefixo de exemplo"))
    groups = defaultdict(list)
    for item in files:
        extension = Path(item.path).suffix.lower() or "(sem extensão)"
        groups[(item.root, extension, item.format.name, item.format.endian)].append(item)
    for key, items in sorted(groups.items()):
        sizes = [item.size for item in items]
        table.writerow((*key, len(items), sum(sizes), min(sizes), max(sizes), items[0].prefix))

    section("EXECUTÁVEIS E DLLs", ("raiz", "caminho", "formato", "arquitetura", "endian",
                                   "bytes", "SHA-1", "observação"))
    for item in files:
        if item.sha1:
            table.writerow((item.root, item.path, item.format.name, item.format.arch, item.format.endian,
                            item.size, item.sha1, item.format.detail))

    section("METADADOS PS3", ("raiz", "caminho", "campo", "valor"))
    for item in files:
        for key, value in sorted(item.metadata.items()):
            table.writerow((item.root, item.path, key, value))

    section("INDÍCIOS POR STRINGS", ("raiz", "família", "arquivos", "exemplos"))
    evidence = defaultdict(dict)
    for item in files:
        for (family, token, encoding), offset in item.markers.items():
            evidence[(item.root, family)].setdefault(item.path, f"{token} {encoding} @{offset:#x}")
    for (root_id, family), paths in sorted(evidence.items()):
        examples = " | ".join(f"{path} [{paths[path]}]" for path in sorted(paths)[:3])
        table.writerow((root_id, family, len(paths), examples))

    section("ARQUIVOS", ("raiz", "caminho", "bytes", "prefixo de até 32 bytes", "formato",
                         "endian", "arquitetura", "offset/bytes/entropia", "SHA-1", "detalhe", "strings"))
    for item in files:
        markers = " | ".join(
            f"{token} {encoding} @{offset:#x}"
            for (_, token, encoding), offset in sorted(item.markers.items())
        )
        table.writerow((item.root, item.path, item.size, item.prefix, item.format.name,
                        item.format.endian, item.format.arch, item.samples, item.sha1,
                        item.format.detail, markers))

    if issues:
        print("\n[OCORRÊNCIAS DE LEITURA]", file=stream)
        for issue in issues:
            print(issue, file=stream)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path, help="pastas ou arquivos de entrada")
    parser.add_argument("--output", type=Path, help="arquivo de relatório novo em UTF-8")
    args = parser.parse_args()

    roots = []
    for index, path in enumerate(args.paths, start=1):
        root = Path(os.path.abspath(path))
        if not (root.is_file() or root.is_dir()):
            parser.error(f"entrada indisponível: {path}")
        roots.append((f"R{index}", root))

    output = Path(os.path.abspath(args.output)) if args.output else None
    if output and output.exists():
        parser.error(f"o relatório já existe: {output}")

    issues = []
    files = [item for tag, root in roots for item in inventory_root(tag, root, output, issues)]
    if output:
        try:
            with output.open("x", encoding="utf-8", newline="") as stream:
                write_report(stream, roots, files, issues)
        except OSError as error:
            parser.exit(2, f"Erro ao gravar o relatório. {error}\n")
        print(f"{len(files)} arquivos inventariados em {output}")
    else:
        write_report(sys.stdout, roots, files, issues)
    return int(bool(issues))


if __name__ == "__main__":
    sys.exit(main())
