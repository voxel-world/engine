import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest


MOCK_SOURCE = r'''
import json
import os
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

kind, *args = sys.argv[1:]
config = json.loads(Path(os.environ['VW_CHECK_SCENARIO']).read_text())
with Path(config['trace']).open('a') as output:
    output.write(json.dumps({'kind': kind, 'args': args, 'ready': os.environ.get('VW_CHECK_READY')}) + '\n')
if os.environ.get('VW_CHECK_READY') != 'yes':
    sys.exit(41)
if kind == 'cmake':
    print('fixture build only')
    sys.exit(config.get('build_exit', 0))
if kind != 'ctest':
    sys.exit(42)
pattern = args[args.index('-R') + 1]
names = [name for name in config.get('tests', ['selection alpha', 'selection beta']) if re.search(pattern, name)]
if '--show-only=json-v1' in args:
    if config.get('discovery_exit'):
        print('fixture discovery error', file=sys.stderr)
        sys.exit(config['discovery_exit'])
    if config.get('bad_discovery'):
        print('not JSON')
    else:
        print(json.dumps({'tests': [{'name': name} for name in names]}))
    sys.exit(0)
xml = ET.Element('testsuite')
failed = config.get('failed', [])
skipped = config.get('skipped', [])
for name in config.get('result_names', names):
    case = ET.SubElement(xml, 'testcase', name=name, status='notrun' if name in skipped or name in config.get('notrun', []) else 'run')
    if name in skipped:
        ET.SubElement(case, 'skipped')
    elif name in failed:
        ET.SubElement(case, 'failure', message='fixture baseline failure')
ET.ElementTree(xml).write(args[args.index('--output-junit') + 1], encoding='unicode')
print('fixture tests only')
sys.exit(config.get('test_exit', 8 if failed else 0))
'''


@unittest.skipUnless(os.name == 'nt', 'Windows runner fixtures require Windows')
class CheckRunnerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pwsh = shutil.which('pwsh')
        if not cls.pwsh:
            raise unittest.SkipTest('PowerShell 7 is not installed')
        cls.runner = Path(__file__).resolve().with_name('check.ps1')

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='vw build runner fixtures ')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.build = self.root / 'configured build with spaces'
        self.build.mkdir()
        self.artifacts = self.root / 'external artifacts'
        self.mock = self.root / 'tool implementation.py'
        self.mock.write_text(MOCK_SOURCE, encoding='utf-8')
        self.tools = {}
        for kind in ('cmake', 'ctest', 'ninja'):
            tool = self.root / (kind + ' mock.cmd')
            tool.write_text('@echo off\n"' + sys.executable + '" "' + str(self.mock) + '" ' + kind + ' %*\nexit /b %errorlevel%\n')
            self.tools[kind] = tool
        self.vcvars = self.root / 'vcvars mock.cmd'
        self.write_vcvars()
        (self.build / 'CMakeCache.txt').write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=Release\n'
            'VW_BUILD_GFX:BOOL=OFF\nVW_WARNINGS_AS_ERRORS:BOOL=ON\n'
            'CMAKE_MAKE_PROGRAM:FILEPATH=' + str(self.tools['ninja']) + '\n', encoding='utf-8')
        self.trace = self.root / 'invocations.jsonl'
        self.config = self.root / 'scenario.json'

    def write_vcvars(self, exit_code=0):
        self.vcvars.write_text('@echo off\nset "VCToolsInstallDir=' + str(self.root) + '"\nset "VW_CHECK_READY=yes"\nexit /b ' + str(exit_code) + '\n')

    def invoke(self, scenario=None, mode='test', regex='^selection (alpha|beta)$', extra=None):
        config = {'trace': str(self.trace)}
        config.update(scenario or {})
        self.config.write_text(json.dumps(config), encoding='utf-8')
        environment = dict(os.environ, VW_CHECK_SCENARIO=str(self.config), VW_CHECK_PRIVATE='fixture-private-value')
        command = [self.pwsh, '-NoProfile', '-File', str(self.runner), '-BuildDir', str(self.build),
                   '-Mode', mode, '-ArtifactDir', str(self.artifacts), '-VcVarsPath', str(self.vcvars),
                   '-CMakePath', str(self.tools['cmake']), '-CTestPath', str(self.tools['ctest'])]
        if mode != 'shaders':
            command += ['-Targets', 'unit_tests']
        if mode == 'test':
            command += ['-TestRegex', regex]
        for flag in ('-CMakePath', '-CTestPath', '-VcVarsPath'):
            if flag in (extra or []):
                offset = command.index(flag)
                del command[offset:offset + 2]
        command += extra or []
        process = subprocess.run(command, capture_output=True, text=True, env=environment, timeout=45)
        reports = list(self.artifacts.glob('*/summary.json'))
        self.assertEqual(len(reports), 1, process.stdout + process.stderr)
        result = json.loads(reports[0].read_text(encoding='utf-8-sig'))
        self.assertEqual(process.returncode, result['exit_code'], process.stdout + process.stderr)
        return process.returncode, result

    def calls(self):
        if not self.trace.exists():
            return []
        return [json.loads(line) for line in self.trace.read_text().splitlines()]

    def test_selection_spaces_and_child_environment(self):
        code, result = self.invoke({'tests': ['selection alpha', 'selection beta', 'unselected gamma']})
        self.assertEqual(code, 0, result)
        self.assertEqual(result['selected_count'], 2)
        self.assertEqual(result['executed_count'], 2)
        self.assertEqual(result['passed_count'], 2)
        self.assertEqual(result['selected_tests'], ['selection alpha', 'selection beta'])
        self.assertEqual([call['kind'] for call in self.calls()], ['cmake', 'ctest', 'ctest'])
        self.assertTrue(all(call['ready'] == 'yes' for call in self.calls()))
        self.assertEqual(self.calls()[0]['args'], ['--build', str(self.build), '--target', 'unit_tests'])
        self.assertTrue(result['headless'])
        self.assertTrue(result['warnings_as_errors'])
        for path in self.artifacts.rglob('*.log'):
            self.assertNotIn('fixture-private-value', path.read_text(encoding='utf-8'))

    def test_zero_discovery_stops_before_execution(self):
        code, result = self.invoke(regex='^absent$')
        self.assertEqual(code, 65, result)
        self.assertEqual(result['status'], 'zero_tests')
        self.assertEqual(result['selected_count'], 0)
        self.assertEqual(len(self.calls()), 2)

    def test_build_failure_preserves_native_code(self):
        code, result = self.invoke({'build_exit': 13})
        self.assertEqual(code, 13, result)
        self.assertEqual(result['status'], 'build_failed')
        self.assertEqual(result['commands'][0]['exit_code'], 13)
        self.assertEqual(len(self.calls()), 1)

    def test_discovery_failure_preserves_native_code(self):
        code, result = self.invoke({'discovery_exit': 12})
        self.assertEqual(code, 12, result)
        self.assertEqual(result['status'], 'discovery_failed')
        self.assertEqual(len(self.calls()), 2)

    def test_environment_failure_is_distinct(self):
        self.write_vcvars(7)
        code, result = self.invoke()
        self.assertEqual(code, 69, result)
        self.assertEqual(result['status'], 'environment_error')
        self.assertEqual(result['environment']['exit_code'], 7)
        self.assertEqual(self.calls(), [])

    def test_failed_tests_are_reported_without_baseline_filtering(self):
        code, result = self.invoke({'failed': ['selection beta']})
        self.assertEqual(code, 8, result)
        self.assertEqual(result['status'], 'tests_failed')
        self.assertEqual(result['executed_count'], 2)
        self.assertEqual(result['failed_count'], 1)
        self.assertEqual(result['failed_tests'], ['selection beta'])
        self.assertEqual(result['baseline_assessment'], 'not_performed')

    def test_disabled_only_is_not_success(self):
        code, result = self.invoke({'tests': ['selection alpha'], 'skipped': ['selection alpha']})
        self.assertEqual(code, 65, result)
        self.assertEqual(result['executed_count'], 0)
        self.assertEqual(result['skipped_count'], 1)

    def test_invalid_discovery_is_not_success(self):
        code, result = self.invoke({'bad_discovery': True})
        self.assertEqual(code, 66, result)
        self.assertEqual(result['status'], 'invalid_discovery')
        self.assertEqual(len(self.calls()), 2)

    def test_selection_mismatch_is_not_success(self):
        code, result = self.invoke({'result_names': ['unselected gamma']})
        self.assertEqual(code, 66, result)
        self.assertEqual(result['status'], 'invalid_results')

    def test_build_mode_does_not_run_ctest(self):
        code, result = self.invoke(mode='build')
        self.assertEqual(code, 0, result)
        self.assertEqual([call['kind'] for call in self.calls()], ['cmake'])

    def test_shader_mode_uses_the_known_shader_target(self):
        code, result = self.invoke(mode='shaders')
        self.assertEqual(code, 0, result)
        self.assertEqual(result['targets'], ['vw_compile_shaders'])
        self.assertEqual(self.calls()[0]['args'][-1], 'vw_compile_shaders')

    def test_missing_executable_is_an_environment_error(self):
        code, result = self.invoke(extra=['-CMakePath', str(self.root / 'absent.exe')])
        self.assertEqual(code, 69, result)
        self.assertEqual(result['status'], 'environment_error')
        self.assertEqual(self.calls(), [])

    def test_failed_to_start_test_is_not_reported_as_passed_or_skipped(self):
        code, result = self.invoke({'tests': ['selection alpha'], 'failed': ['selection alpha'], 'notrun': ['selection alpha']})
        self.assertEqual(code, 8, result)
        self.assertEqual(result['status'], 'tests_failed')
        self.assertEqual(result['executed_count'], 0)
        self.assertEqual(result['failed_count'], 1)
        self.assertEqual(result['skipped_count'], 0)

    def test_wrong_generator_does_not_invoke_tools(self):
        cache = self.build / 'CMakeCache.txt'
        cache.write_text(cache.read_text().replace('Ninja', 'Visual Studio 17 2022'))
        code, result = self.invoke()
        self.assertEqual(code, 64, result)
        self.assertEqual(result['status'], 'input_error')
        self.assertEqual(self.calls(), [])

    def test_missing_cache_does_not_configure(self):
        (self.build / 'CMakeCache.txt').unlink()
        code, result = self.invoke()
        self.assertEqual(code, 64, result)
        self.assertEqual(result['status'], 'input_error')
        self.assertEqual(self.calls(), [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
