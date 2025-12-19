project(
  'gst-zstddec',
  'c',
  version: '0.1.0',
  default_options: ['warning_level=2']
)

gst_dep = dependency('gstreamer-1.0', version: '>=1.18')
gst_base_dep = dependency('gstreamer-base-1.0', version: '>=1.18')

gstreamer_plugindir = join_paths(
  get_option('libdir'),
  'gstreamer-1.0'
)

subdir('src')
