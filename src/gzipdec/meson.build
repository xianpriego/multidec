zlib_dep = dependency('zlib')

shared_library(
  'gstgzipdec',
  'gstgzipdec.c',
  dependencies: [
    gst_dep,
    gst_base_dep,
    zlib_dep,
  ],
  install: true,
  install_dir: gstreamer_plugindir
)
