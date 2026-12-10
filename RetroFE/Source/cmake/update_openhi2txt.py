#!/usr/bin/env python3
"""Refresh OpenHi2Txt before configuration, never during a frozen build."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys


class UpdateError(RuntimeError):
    pass


def git(directory, *arguments):
    executable = shutil.which('git')
    if not executable:
        return 127, ''
    env = dict(os.environ, GIT_TERMINAL_PROMPT='0', GCM_INTERACTIVE='Never')
    settings = []
    count = env.get('GIT_CONFIG_COUNT', '')
    if count.isdigit() and int(count) > 0:
        for index in range(int(count)):
            key = env.get('GIT_CONFIG_KEY_' + str(index))
            if key is None:
                break
            settings.extend(('-c', key + '=' + env.get('GIT_CONFIG_VALUE_' + str(index), '')))
        else:
            env['GIT_CONFIG_COUNT'] = '0'
        if env.get('GIT_CONFIG_COUNT') != '0':
            settings = []
    try:
        result = subprocess.run(
            [executable, *settings, '-c', 'credential.interactive=false',
             '-c', 'http.lowSpeedLimit=1', '-c', 'http.lowSpeedTime=15',
             '-C', str(directory), *arguments], env=env, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=45)
        return result.returncode, result.stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return 124, ''


def update(source_root, skip=False):
    root = Path(source_root).resolve()
    module = root / 'ThirdParty/openhi2txt'
    project = module / 'CMakeLists.txt'
    result = dict(updated=False, revision=None, reason='source-archive', warnings=[])

    def retain(reason, warning=None):
        result['reason'] = reason
        if warning:
            result['warnings'].append(warning)
        return result

    if not project.is_file():
        if skip:
            raise UpdateError('OpenHi2Txt is missing; initialize it before skipping updates.')
        code, repo = git(root, 'rev-parse', '--show-toplevel')
        if code:
            raise UpdateError('OpenHi2Txt is missing and this is not an initialized Git checkout.')
        repo = Path(repo).resolve()
        try:
            relative = module.relative_to(repo).as_posix()
        except ValueError as error:
            raise UpdateError('Dependency is outside the discovered checkout.') from error
        code, entry = git(repo, 'ls-files', '--stage', '--', relative)
        if code or not entry.startswith('160000 '):
            raise UpdateError('OpenHi2Txt is missing and is not a registered submodule.')
        if git(repo, 'submodule', 'update', '--init', '--recursive', '--', relative)[0]:
            raise UpdateError('Could not initialize OpenHi2Txt; check connectivity.')

    code, module_root = git(module, 'rev-parse', '--show-toplevel')
    if code or Path(module_root).resolve() != module:
        return retain('source-archive', 'No dependency Git metadata; using supplied OpenHi2Txt source.')
    code, head = git(module, 'rev-parse', 'HEAD')
    if code:
        raise UpdateError('Cannot identify the existing OpenHi2Txt revision.')
    result['revision'] = result['previous_revision'] = head
    if skip:
        return retain('skipped')
    code, status = git(module, 'status', '--porcelain', '--untracked-files=normal')
    if code:
        raise UpdateError('Cannot check OpenHi2Txt for local changes.')
    if status:
        return retain('local-changes', 'OpenHi2Txt has local/nested changes; preserving its checkout.')
    if git(module, 'fetch', '--no-tags', 'origin', 'main')[0]:
        return retain('offline', 'Could not fetch OpenHi2Txt main; using the existing revision.')
    code, target = git(module, 'rev-parse', 'FETCH_HEAD')
    if code:
        raise UpdateError('Cannot identify fetched OpenHi2Txt main.')
    if target != head:
        ancestry = git(module, 'merge-base', '--is-ancestor', head, target)[0]
        if ancestry == 1:
            return retain('local-commits', 'OpenHi2Txt has local/diverged commits; preserving its checkout.')
        if ancestry:
            raise UpdateError('Cannot verify update ancestry.')
        if git(module, 'checkout', '--detach', target)[0]:
            raise UpdateError('Could not switch to fetched main; no forced checkout was attempted.')
    if git(module, 'submodule', 'update', '--init', '--recursive')[0]:
        restored = git(module, 'checkout', '--detach', head)[0] == 0
        restored = git(module, 'submodule', 'update', '--init', '--recursive', '--no-fetch')[0] == 0 and restored
        if not restored:
            raise UpdateError('Nested dependency update failed; inspect the checkout before building.')
        return retain('nested-rollback', 'Nested dependency update failed; restored the previous revision.')
    result.update(revision=target, updated=target != head, reason='updated' if target != head else 'current')
    code, nested = git(module, 'submodule', 'status', '--recursive')
    if code:
        raise UpdateError('Cannot record nested dependency selections.')
    result['nested_submodules'] = nested.splitlines()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument('--skip-update', action='store_true')
    parser.add_argument('--receipt', type=Path)
    args = parser.parse_args()
    try:
        result = update(args.source_root, args.skip_update)
    except UpdateError as error:
        parser.exit(1, str(error) + '\n')
    for warning in result['warnings']:
        print('WARNING: ' + warning, file=sys.stderr)
    if args.receipt:
        args.receipt.parent.mkdir(parents=True, exist_ok=True)
        args.receipt.write_text(json.dumps(result, indent=2) + '\n')
    print('Using OpenHi2Txt ' + (result['revision'] or 'source archive'))


if __name__ == '__main__':
    main()
