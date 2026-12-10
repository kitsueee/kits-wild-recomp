# Your game files go here

Copy **your own dump** of *The Legend of Zelda: Breath of the Wild* (Wii U, USA, update v1.5.0 / v208) into this
folder. Nothing in here except this README is ever committed (see `.gitignore`).

```
game/
  base/     the base game title (00050000101c9400): contains code/, content/, meta/
  update/   the update title (0005000e101c9400): contains code/U-King.rpx, content/, meta/
  dlc/      optional, the DLC title (0005000c101c9400): contains content/
```

Each folder is the title folder from your dump (the one holding `code`, `content` and `meta`). With the files here:

- generate the game code with `cafe-recomp game/update/code/U-King.rpx <out dir> hooks.txt`
- run `build-game/botw` without folder arguments; it finds this folder by itself.

No game files, keys or download links are provided by this project.
