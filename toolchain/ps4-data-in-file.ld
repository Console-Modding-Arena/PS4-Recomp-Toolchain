/* SPDX-License-Identifier: MIT
 *
 * Gives .bss real (zero) bytes in the file, padded to a 16 KiB page, so the last RW segment has
 * p_filesz == p_memsz.
 *
 * Why: on the console, WWE's eboot was refused by the PS4's dynamic linker before any of its code ran
 * ([rtld] reloc_non_plt failed, PRX_INVALID_IMAGE, 2026-12-25). The relocation it refused was the
 * first R_X86_64_RELATIVE whose target lies in .bss, and the crash report's data mapping ended where
 * the segment's file bytes end. With .bss inside the file there is nothing past that end to point at.
 *
 * Added after the kit's full script (orbis-tls.ld), which it extends rather than replaces: a section
 * that has contents and follows .bss in the same segment makes the linker allocate file space for
 * .bss too. The large-model data (.ldata, .lbss: ReXGlue has some) would otherwise land after the
 * filler as orphans, each .lbss.* its own NOBITS section, so they are gathered here ahead of it.
 */
SECTIONS
{
  .ldata : { *(.ldata .ldata.*) }
  .lbss : { *(.lbss .lbss.*) }
  .data.bss_in_file : { BYTE(0); . = ALIGN(0x4000); }
}
INSERT AFTER .bss;
