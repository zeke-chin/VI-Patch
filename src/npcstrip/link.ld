/* NPC no clothing: linked at its RVA in the payload's own memory block (src/caves.map zone "own"), like gyro/ */
ENTRY(npc_entry)

NS_S            = 0xE806000;   /* struct NS, 0x8000 B (npc.c) */
RS_S            = 0xE814000;
IMAGE           = 0;
SAVE_NAME       = 0xC045230;
SAVE_AUTO       = 0x658FBD9;
SAVE_NEXT       = 0x658FC55;
G_PAD0          = 0xE063630;   /* pad 0 (vipatch.c PAD0_HELD - 0x30) */
G_SCRIPTLOCK    = 0xE6B6F10;
G_OUTFITLOCK    = 0xB0F8B50;
G_OUTFITSLOTS   = 0xB106568;
G_OUTFITINVALID = 0xC31DDF0;
G_PLAYERPED     = 0xDCDBCB0;
G_POOLS         = 0xE799500;
G_PIECEDB       = 0xE55FB00;
G_PIECETAB      = 0xE55FC38;
G_PIECETABN     = 0xE55FC40;
G_LOCK          = 0x1050;
G_UNLOCK        = 0x1000;
G_NEWREQ        = 0x29A9870;
G_RELEASE       = 0x29ABD90;
G_CAPTURE       = 0x29AC4B0;
G_SETFLAG       = 0x1FD29E0;
G_REMOVECAT     = 0x29AC110;
G_ADDPIECE      = 0x5C349E0;
G_FINALIZE      = 0x5C48470;
G_APPLY         = 0x5C38EE0;
G_COMP32        = 0x8DB50;
G_APPPOST       = 0x256FF10;
G_PIECEFIND     = 0x42DEB0;
G_DEFAULTVAR    = 0x8B047B0;
G_FCOPY4        = 0x496E40;
G_FNOP          = 0x12D0;

SECTIONS {
  . = 0xE804000;
  .text : { npc.o(.text.entry) npc.o(.text* .rodata* .data*) }
  ASSERT(. <= 0xE806000, "npc code too big (0xE806000 = NS_S)")
  . = 0xE812000;
  .rotsave : { rotsave.o(.text.entry) rotsave.o(.text* .rodata* .data*) }
  ASSERT(. <= RS_S, "rotating save code too big")
  .got : { *(.got*) }
  ASSERT(SIZEOF(.got) == 0, "own block needs RIP-relative symbols, not a GOT")
  .bss : { *(.bss*) *(COMMON) }
  ASSERT(SIZEOF(.bss) == 0, "npc: no globals, state goes in NS_S")
  /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}
