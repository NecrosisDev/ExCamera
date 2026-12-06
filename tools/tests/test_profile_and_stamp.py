"""Standard-library unit tests for tools/profile.py's request flow, build.py's commit stamp and the release rules."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / 'tools'
for candidate in (str(ROOT), str(TOOLS)):
    if candidate not in sys.path:
        sys.path.insert(0, candidate)

import build  # noqa: E402

# tools/profile.py shares its name with a standard-library module: load it by path.
_spec = importlib.util.spec_from_file_location('excamera_profile_tool', TOOLS / 'profile.py')
profile_tool = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(profile_tool)


class ProfileRequestTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp(prefix='excamera-profile-'))
        self.addCleanup(shutil.rmtree, self.folder, True)

    def write_status(self, build_name='0.3.0-prof1', pid=None):
        (self.folder / 'profiles').mkdir(exist_ok=True)
        (self.folder / 'profiles' / 'status.json').write_text(json.dumps({
            'schema': 1, 'build': build_name, 'pid': os.getpid() if pid is None else pid,
            'request': '', 'state': 'idle', 'error': '', 'label': '', 'report': ''}), encoding='utf-8')

    def test_missing_control_file_is_created_idle_and_missing_status_is_explained(self):
        # The mod writes nothing until profiling.ini exists, so asking for status leaves an idle one.
        with self.assertRaisesRegex(ValueError, 'No profiler status'):
            profile_tool.request_status(self.folder, wait=0)
        text = (self.folder / 'profiling.ini').read_text(encoding='utf-16')
        self.assertIn('Enabled=0', text)
        self.assertNotIn('Request=', text)
        self.assertFalse((self.folder / 'profiles').exists())  # only the mod makes that folder

    def test_missing_settings_folder_is_not_created(self):
        missing = self.folder / 'not-here'
        with self.assertRaisesRegex(ValueError, 'No ExCamera settings folder'):
            profile_tool.request_status(missing, wait=0)
        self.assertFalse(missing.exists())

    def test_existing_control_file_is_left_alone(self):
        control = self.folder / 'profiling.ini'
        control.write_text('[Profile]\r\nEnabled=1\r\nRequest=' + 'a' * 32 + '\r\n', encoding='utf-16')
        before = control.read_bytes()
        self.write_status()
        result = profile_tool.request_status(self.folder, wait=0)
        self.assertEqual(control.read_bytes(), before)
        self.assertTrue(result['process_alive'])
        self.assertEqual(result['requested'], 'a' * 32)
        self.assertTrue(result['pending'])

    def test_start_writes_a_request_bound_to_the_live_process(self):
        self.write_status()
        request = profile_tool.start(self.folder, 'baseline', seconds=30, every=32, wait=0)
        text = (self.folder / 'profiling.ini').read_text(encoding='utf-16')
        self.assertRegex(request, r'^[0-9a-f]{32}$')
        for line in ('Enabled=1', 'Request=' + request, 'Label=baseline', 'Seconds=30', 'SampleEvery=32',
                     'TargetPID={}'.format(os.getpid())):
            self.assertIn(line, text)

    def test_start_still_refuses_a_build_without_the_profiling_suffix_or_a_dead_process(self):
        self.write_status(build_name='0.3.0')
        with self.assertRaisesRegex(ValueError, 'No live profiling build'):
            profile_tool.start(self.folder, 'baseline', wait=0)
        self.write_status(pid=0x7FFFFFF0)
        with self.assertRaisesRegex(ValueError, 'No live profiling build'):
            profile_tool.start(self.folder, 'baseline', wait=0)

    def test_stop_disables_without_a_request(self):
        profile_tool.stop(self.folder)
        self.assertEqual((self.folder / 'profiling.ini').read_bytes().decode('utf-16'), '[Profile]\r\nEnabled=0\r\n')


@unittest.skipUnless(shutil.which('git'), 'git is not installed')
class SourceCommitTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp(prefix='excamera-stamp-'))
        self.addCleanup(shutil.rmtree, self.folder, True)

    def git(self, *args):
        environment = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_SYSTEM=os.devnull)
        return subprocess.run(['git', '-c', 'user.name=test', '-c', 'user.email=test@example.invalid',
                               '-c', 'commit.gpgsign=false', '-c', 'core.autocrlf=false', *args],
                              cwd=self.folder, check=True, capture_output=True, text=True, env=environment).stdout.strip()

    def test_not_a_repository_is_unknown(self):
        self.assertEqual(build.source_commit(self.folder), 'unknown')

    def test_a_folder_inside_someone_elses_repository_is_unknown(self):
        self.git('init', '-q')
        inner = self.folder / 'unpacked-source'
        inner.mkdir()
        self.assertEqual(build.source_commit(inner), 'unknown')

    def test_no_commit_yet_is_unknown(self):
        self.git('init', '-q')
        self.assertEqual(build.source_commit(self.folder), 'unknown')

    def test_clean_dirty_and_the_release_stamp(self):
        self.git('init', '-q')
        (self.folder / 'src').mkdir()
        header = self.folder / 'src' / 'build_identity.h'
        header.write_text('#define FP_BUILD "0.3.0"\n', encoding='utf-8')
        other = self.folder / 'build.py'
        other.write_text('one\n', encoding='utf-8')
        self.git('add', '.')
        self.git('commit', '-q', '-m', 'first')
        head = self.git('rev-parse', 'HEAD')
        self.assertRegex(head, r'^[0-9a-f]{40}$')
        self.assertEqual(build.source_commit(self.folder), head)
        (self.folder / 'notes.txt').write_text('untracked\n', encoding='utf-8')  # untracked files are not the source
        self.assertEqual(build.source_commit(self.folder), head)
        # Release CI stamps FP_BUILD into its checkout of the tagged commit: still that commit.
        header.write_text('#define FP_BUILD "0.4.0"\n', encoding='utf-8')
        self.assertEqual(build.source_commit(self.folder), head)
        other.write_text('two\n', encoding='utf-8')
        self.assertEqual(build.source_commit(self.folder), head + '-dirty')

    def test_this_checkout_reports_its_head(self):
        self.assertRegex(build.source_commit(), r'^([0-9a-f]{40}(-dirty)?|unknown)$')


class ReleaseRuleTests(unittest.TestCase):
    def test_checked_in_manifest_is_a_structural_placeholder(self):
        # build.py stamps FP_BUILD into the packaged copy; the checked-in version is never the release's.
        self.assertEqual(build.validate_manifest(ROOT / 'manifest.toml'), '0.0.0')

    def test_auto_release_tags_only_main_and_checks_manifest_structure_only(self):
        workflow = (ROOT / '.github/workflows/auto-release.yml').read_text(encoding='utf-8')
        self.assertIn("if: github.ref == 'refs/heads/main'", workflow)
        self.assertIn("if: github.ref != 'refs/heads/main'", workflow)
        self.assertIn("build.validate_manifest(Path('manifest.toml'))", workflow)
        self.assertNotIn('expected_version', workflow)
        # the tag job is the guarded one
        tag_job = workflow.split('\n  tag:\n', 1)[1]
        self.assertTrue(tag_job.lstrip().startswith("if: github.ref == 'refs/heads/main'"))

    def test_build_identity_has_one_version_and_a_fallback_commit(self):
        header = (ROOT / 'src/build_identity.h').read_text(encoding='utf-8')
        self.assertRegex(build.read_define(header, 'FP_BUILD'), r'^\d+\.\d+\.\d+')
        self.assertIn('#ifndef FP_SOURCE_COMMIT', header)
        self.assertIn('#define FP_SOURCE_COMMIT "unknown"', header)


if __name__ == '__main__':
    unittest.main()
