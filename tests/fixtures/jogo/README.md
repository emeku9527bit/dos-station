# Jogo da Velha — 8086

`JOGO.EXE` is an unmodified build of Rafael Sanguini Colagrossi's 8086
Tic-Tac-Toe. It is used by the BIOS acceptance test under the author's MIT
license reproduced in this directory.
[Pinned author source](https://github.com/rsanguini/jogo-da-velha-assembly/tree/8b81ecc947491b350b3c1877455e69658305a6fc)

Save `src/jogo_da_velha.asm` from that revision as `jogo.asm`. The source
SHA-256 is `dc06fc96099cbbfbea361da63431dffc7f56788688a1efc8d690fad3c02f3ac0`.
The fixture was built with Open Watcom 2.0 beta dated 2026-11-01.

```sh
wasm -q -0 -fo=jogo.obj jogo.asm
wlink option quiet format dos name JOGO.EXE file jogo.obj
```

`JOGO.EXE` SHA-256 is
`16685c384118920fc94a3e278cb4bff7aff4a0393d007f14bd1e466ffc941340`.
