"""Lista os endereços de código achados nas pilhas de um core dump (ESP32-S3 / ESP32-P4).

Para quando o esp-coredump recusa o dump (o ELF não é exatamente o do build gravado): as
pilhas guardadas ainda contêm os endereços de retorno, e o addr2line do build mais
próximo dá um backtrace coerente. Passos completos em docs/rede-e-watchdog.md.

Uso (pyelftools instalado):
    python tools/coredump_scan.py <firmware.elf> <coredump.bin>
Saída: uma linha por tarefa (TCB + pilha), "SEG <endereço> <bytes> <endereços de código...>".
A primeira pilha com muitos endereços costuma ser a tarefa que estava rodando no travamento.
"""
import io
import struct
import sys

from elftools.elf.elffile import ELFFile


def main():
    elf_path, dump_path = sys.argv[1], sys.argv[2]
    fw = ELFFile(open(elf_path, "rb"))
    code = [(s["sh_addr"], s["sh_addr"] + s["sh_size"])
            for s in fw.iter_sections() if s["sh_flags"] & 4 and s["sh_size"]]   # SHF_EXECINSTR

    raw = open(dump_path, "rb").read()
    start = raw.find(b"\x7fELF")                     # a partição tem um cabeçalho antes do ELF
    if start < 0:
        sys.exit("sem ELF no dump (partição vazia?)")
    total = struct.unpack_from("<I", raw, 0)[0]       # tamanho total gravado no cabeçalho

    core = ELFFile(io.BytesIO(raw[start:total]))

    for seg in core.iter_segments():
        if seg["p_type"] != "PT_LOAD":
            continue
        data, va = seg.data(), seg["p_vaddr"]
        hits = [w for (w,) in struct.iter_unpack("<I", data[:len(data) // 4 * 4])
                if any(a <= w < b for a, b in code)]
        if hits:
            print("SEG %08x %d" % (va, len(data)), " ".join("%08x" % h for h in hits))


if __name__ == "__main__":
    main()
