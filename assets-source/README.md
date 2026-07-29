# Source assets

Tracked authoring assets live below this directory with strict sibling
`.assetmeta` files. Build them with:

```bash
cmake --build --preset linux-gcc-debug --target arpg_assets
```

The generated `catalog.arpgcat` and immutable objects are written below the
active build directory's `assets-compiled` directory and are not committed.
