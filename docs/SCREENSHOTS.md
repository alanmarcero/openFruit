# Screenshots

## OpenVST Manager preview

OpenVST Manager shows `docs/screenshots/preview.png` from `main` of `openFruit-releases` (see `screenshotPath` in its catalog) and bundles a copy as `public/bundled-screenshots/openFruit.png`; the GitHub release body and README hero point at the same file. Refresh it with the main editor capture whenever the UI changes, and commit it before tagging a release:

```sh
cmake -B build -DOF_BUILD_TOOLS=ON && cmake --build build --config Release --target render_ui_snapshot
build/render_ui_snapshot   # run from the repo root; writes assets/openFruit-*.png
cp assets/openFruit-screenshot.png docs/screenshots/preview.png
```
