test_mapping = executable(
  'test-mapping',
  'test-mapping.c',
  dependencies: [cb_core_dep],
)

test_input_processor = executable(
  'test-input-processor',
  'test-input-processor.c',
  dependencies: [cb_core_dep],
)

test_translator = executable(
  'test-translator',
  'test-translator.c',
  dependencies: [cb_core_dep],
)

test_svg_assets = executable(
  'test-svg-assets',
  'test-svg-assets.c',
  cb_resources,
  dependencies: [cb_svg_dep],
)

test_cli = executable(
  'test-cli',
  'test-cli.c',
  dependencies: [cb_core_dep],
)

test('mapping', test_mapping)
test('input-processor', test_input_processor)
test('translator', test_translator)
test('svg-assets', test_svg_assets)
test('cli', test_cli)
