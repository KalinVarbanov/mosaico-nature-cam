# main

Composition root: Iris boot probe, NVS, Recovery RPC, photo storage, camera
pipeline, GSP display and the `app_nature_cam` controller. It holds handles
only and contains no application logic.

Startup order matters: Recovery support starts first so the device stays
reachable if the UI bundle, display or camera fails. Missing photo storage is
logged and the live preview still runs.

Private dependencies: `app_camera`, `app_display`, `app_nature_cam`,
`app_photos`, Iris, Recovery and the GSP bundle/Iris components.
