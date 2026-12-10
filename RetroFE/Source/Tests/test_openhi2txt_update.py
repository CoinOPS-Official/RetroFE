import importlib.util
import os
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'openhi_update', Path(__file__).resolve().parents[1] / 'cmake/update_openhi2txt.py')
updater = importlib.util.module_from_spec(spec)
spec.loader.exec_module(updater)


@unittest.skipUnless(shutil.which('git'), 'Git is required for dependency fixtures')
class UpdateTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='retrofe-openhi-update-')
        self.work = Path(self.temporary.name).resolve()
        self.protocol = patch.dict(os.environ, {'GIT_ALLOW_PROTOCOL': 'file'})
        self.protocol.start()
        self.upstream = self.work / 'upstream'
        self.repo = self.work / 'checkout'
        self.root = self.repo / 'RetroFE'
        self.module = self.root / 'ThirdParty/openhi2txt'
        self.upstream.mkdir()
        (self.root / 'Source').mkdir(parents=True)
        self.run_git(self.upstream, 'init')
        self.run_git(self.upstream, 'symbolic-ref', 'HEAD', 'refs/heads/main')
        (self.upstream / 'CMakeLists.txt').write_text('# baseline\n')
        self.run_git(self.upstream, 'add', 'CMakeLists.txt')
        self.run_git(self.upstream, 'commit', '-m', 'baseline')
        self.baseline = self.run_git(self.upstream, 'rev-parse', 'HEAD')
        self.run_git(self.repo, 'init')
        self.run_git(self.repo, 'submodule', 'add', '-b', 'main', str(self.upstream),
                     'RetroFE/ThirdParty/openhi2txt')
        self.run_git(self.repo, 'commit', '-am', 'register')

    def tearDown(self):
        self.protocol.stop()
        self.assertTrue(self.work.is_relative_to(Path(tempfile.gettempdir()).resolve()))
        self.temporary.cleanup()

    def run_git(self, at, *args):
        code, text = updater.git(at, '-c', 'user.name=UpdateTest', '-c', 'commit.gpgsign=false',
                                 '-c', 'user.email=update@example.invalid',
                                 '-c', 'protocol.file.allow=always', *args)
        self.assertEqual(code, 0, 'Fixture Git failed: ' + ' '.join(args))
        return text

    def advance(self):
        (self.upstream / 'CMakeLists.txt').write_text('# upstream main\n')
        self.run_git(self.upstream, 'commit', '-am', 'advance')
        return self.run_git(self.upstream, 'rev-parse', 'HEAD')

    def test_latest_main(self):
        latest = self.advance()
        result = updater.update(self.root)
        self.assertTrue(result['updated'])
        self.assertEqual(result['revision'], latest)

    def test_uninitialized_clone(self):
        latest = self.advance()
        clone = self.work / 'clone'
        self.run_git(self.work, 'clone', str(self.repo), str(clone))
        self.assertEqual(updater.update(clone / 'RetroFE')['revision'], latest)

    def test_offline_fallback(self):
        self.run_git(self.module, 'remote', 'set-url', 'origin', str(self.work / 'unavailable'))
        result = updater.update(self.root)
        self.assertEqual(result['reason'], 'offline')
        self.assertEqual(result['revision'], self.baseline)

    def test_local_edits(self):
        path = self.module / 'CMakeLists.txt'
        path.write_text('# local edit\n')
        self.advance()
        self.assertEqual(updater.update(self.root)['reason'], 'local-changes')
        self.assertEqual(path.read_text(), '# local edit\n')

    def test_local_commits(self):
        (self.module / 'CMakeLists.txt').write_text('# local commit\n')
        self.run_git(self.module, 'commit', '-am', 'local-only')
        local = self.run_git(self.module, 'rev-parse', 'HEAD')
        self.advance()
        result = updater.update(self.root)
        self.assertEqual(result['reason'], 'local-commits')
        self.assertEqual(result['revision'], local)

    def test_skip_update(self):
        self.advance()
        result = updater.update(self.root, skip=True)
        self.assertEqual(result['reason'], 'skipped')
        self.assertEqual(result['revision'], self.baseline)

    def test_dropped_empty_git_setting(self):
        latest = self.advance()
        with patch.dict(os.environ, {'GIT_CONFIG_COUNT': '1', 'GIT_CONFIG_KEY_0': 'safe.directory'}):
            os.environ.pop('GIT_CONFIG_VALUE_0', None)
            self.assertEqual(updater.update(self.root)['revision'], latest)

    def test_metadata_free_archive(self):
        archive = self.work / 'archive'
        project = archive / 'ThirdParty/openhi2txt/CMakeLists.txt'
        project.parent.mkdir(parents=True)
        project.write_text('# supplied source\n')
        self.assertEqual(updater.update(archive)['reason'], 'source-archive')
        self.assertEqual(project.read_text(), '# supplied source\n')


if __name__ == '__main__':
    unittest.main()
