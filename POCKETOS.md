# PPSSPP for PocketOS

PPSSPP v2.0.2 with the changes that [PocketOS](https://github.com/pocket-foundation/pocket-os) 1.0.0 uses, for the TrimUI Brick Pro (made in December 2026).

- **Original project:** https://github.com/hrydgard/ppsspp. Please report problems with PocketOS to PocketOS, not there.
- **What is changed:** every commit after `v2.0.2` in the branch `pocketos-1.0.0`, one change per commit.
- **Licence:** unchanged, GPL-2.0 or later.
- PocketOS is not affiliated with the original project.

## Work on it

```bash
git clone --recursive -b pocketos-1.0.0 https://github.com/pocket-foundation/ppsspp.git
```

The options PocketOS builds it with are in [`os/package/libretro-ppsspp/libretro-ppsspp.mk`](https://github.com/pocket-foundation/pocket-os/blob/main/os/package/libretro-ppsspp/libretro-ppsspp.mk). A change goes into PocketOS as a patch file (`git format-patch`) in the folder [`os/package/libretro-ppsspp`](https://github.com/pocket-foundation/pocket-os/tree/main/os/package/libretro-ppsspp).
