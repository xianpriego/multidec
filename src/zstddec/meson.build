zstd_dep = dependency('libzstd')

shared_library(
  'gstzstddec',
  'gstzstddec.c',
  dependencies: [
    gst_dep,
    gst_base_dep,
    zstd_dep,
  ],
  install: true,
  install_dir: gstreamer_plugindir
)
