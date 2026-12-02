# Project-local copy of mosaico_module_camera

Copied from the workspace BSP submodule (pinned at 5f88b91) with upstream
esp-mosaico-bsp commit b60f5d8 ("fix: update camera app") applied. That commit
makes the module own CAM_PWDN (low = normal, high = sleep) instead of the
generic sensor driver, which left SC101IOT sensors in standby: SCCB answered
but PCLK/VSYNC never toggled and every frame timed out.

The SC101IOT sensor patch was converted to LF line endings (the ESP-IDF patch
keeps CRLF, matching a Windows IDF checkout); the submodule checkout on
Windows (core.autocrlf=true) has CRLF patches that `git apply` cannot match.

Delete this directory and restore the `mosaico_module_camera` dependency in
`main/idf_component.yml` once the workspace BSP includes b60f5d8.
