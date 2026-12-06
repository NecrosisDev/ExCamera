"""Standard-library release checks and commit notes; never builds or publishes."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
from urllib.parse import quote
import zipfile

ROOT = Path(__file__).resolve().parents[1]
TAG_RE = re.compile(r"v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?")
EXPECTED_FILES = {'ExCamera.exe', 'ExanimaFirstPerson.dll', 'manifest.toml', 'README.txt', 'LICENSE.txt', 'LICENSE-MinHook.txt'}
OPENXR_FILES = EXPECTED_FILES | {'openxr_loader.dll', 'LICENSE-OpenXR.txt'}
EMTK_FILES = {
    'ExanimaFirstPerson.dll',
    'manifest.toml',
    'config.toml',
    'settings.toml',
    'README.md',
    'CHANGELOG.md',
    'LICENSE',
    'README.txt',
    'LICENSE.txt',
    'LICENSE-MinHook.txt',
}


def version_from_tag(tag):
    match = TAG_RE.fullmatch(tag)
    if not match or any(part.isdigit() and len(part) > 1 and part.startswith('0')
                        for part in (match.group(4) or '').split('.')):
        raise ValueError('Expected vX.Y.Z or vX.Y.Z-prerelease (SemVer, no build metadata)')
    return tag[1:]


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, text=True, encoding='utf-8').strip()


def release_context():
    input_tag = os.environ.get('INPUT_TAG', '').strip()
    if input_tag:
        tag = input_tag
        version = version_from_tag(tag)
    else:
        tag = os.environ.get('GITHUB_REF_NAME', '')
        version = version_from_tag(tag)
        if os.environ.get('GITHUB_REF') != 'refs/tags/' + tag:
            raise ValueError('Release requires a tag push or workflow_dispatch tag input')
    if git('rev-parse', 'HEAD') != git('rev-parse', '--verify', 'refs/tags/' + tag + '^{commit}'):
        raise ValueError('Checked-out commit does not match the release tag')
    return tag, version


def prepare():
    tag, version = release_context()
    header = ROOT / 'src/build_identity.h'
    source = header.read_text(encoding='utf-8')
    source, count = re.subn(r'^#define FP_BUILD "[^"\r\n]+"$',
                            '#define FP_BUILD "' + version + '"', source, flags=re.M)
    if count != 1:
        raise ValueError('Expected exactly one FP_BUILD definition')
    header.write_text(source, encoding='utf-8')
    # This only modifies the ephemeral CI checkout, never a source commit/tag.
    with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as output:
        output.write(
            f'version={version}\n'
            f'tag={tag}\n'
            f'commit={git("rev-parse", "HEAD")}\n'
            f'asset=build/ExCamera-{version}-minimal.zip\n'
            f'emtk_asset=build/emtk/ExCamera-{version}-emtk.zip\n'
            f'openxr_asset=build/openxr/ExCamera-{version}-openxr.zip\n'
        )
    print(f'Prepared {tag}; FP_REVISION is unchanged')


def verify_package(version, build_dir=None, emtk=False, openxr=False):
    if emtk and openxr:
        raise ValueError('EMTK and OpenXR are separate packages')
    if not re.fullmatch(r'[\w.-]+', version, flags=re.ASCII):
        raise ValueError('Unsafe package version')
    out_dir = (ROOT / 'build/emtk' if emtk else ROOT / 'build') if build_dir is None else Path(build_dir)
    variant = 'emtk' if emtk else 'openxr' if openxr else 'minimal'
    packages = list(out_dir.glob(f'ExCamera-*-{variant}.zip'))
    expected = out_dir / f'ExCamera-{version}-{variant}.zip'
    if packages != [expected]:
        raise ValueError(f'Expected only {expected.name}, found {[p.name for p in packages]}')
    with zipfile.ZipFile(expected) as archive:
        expected_files = EMTK_FILES if emtk else OPENXR_FILES if openxr else EXPECTED_FILES
        if len(archive.namelist()) != len(expected_files) or set(archive.namelist()) != expected_files:
            raise ValueError('Release ZIP contains missing or unexpected files')
        if archive.testzip() is not None:
            raise ValueError('Release ZIP failed its integrity check')
        for name in expected_files:
            if not archive.getinfo(name).file_size:
                raise ValueError(f'Empty release file: {name}')
        manifest_text = archive.read('manifest.toml').decode('utf-8')
        manifest_versions = re.findall(r'^version = "([^"\r\n]+)"$', manifest_text, re.M)
        if manifest_versions != [version]:
            raise ValueError(f'Release ZIP manifest.toml version {manifest_versions!r} does not match {version!r}')
        if emtk:
            config_text = archive.read('config.toml').decode('utf-8')
            plugin_section = config_text.split('[plugin.author]', 1)[0]
            required = {
                'id': 'excamera', 'name': 'ExCamera', 'version': version,
                'executable': 'ExanimaFirstPerson.dll',
            }
            for key, value in required.items():
                matches = re.findall(r'^' + key + r' = "([^"\r\n]+)"$', plugin_section, re.M)
                if matches != [value]:
                    raise ValueError(f'Release ZIP config.toml {key} {matches!r} does not match {value!r}')
            setting_ids = re.findall(r'^id = "([^"\r\n]+)"$', config_text.split('[plugin.author]', 1)[1], re.M)
            for expected_id in ('head_tracking', 'head_tracking_port'):
                if expected_id not in setting_ids:
                    raise ValueError(f'Release ZIP config.toml missing [[setting]] {expected_id!r}')
            settings_toml = archive.read('settings.toml').decode('utf-8')
            if '[[widget]]' not in settings_toml:
                raise ValueError('Release ZIP settings.toml missing [[widget]] entries')
    if emtk:
        digest = hashlib.sha256(expected.read_bytes()).hexdigest()
        (out_dir / 'SHA256SUMS.txt').write_text(f'{digest}  {expected.name}\n', encoding='ascii', newline='\n')
    print(f'Ready: {expected}')


def header_version():
    source = (ROOT / 'src/build_identity.h').read_text(encoding='utf-8')
    versions = re.findall(r'^#define FP_BUILD "([^"\r\n]+)"$', source, re.M)
    if len(versions) != 1:
        raise ValueError('Expected exactly one FP_BUILD definition')
    return versions[0]


def markdown_text(text):
    text = re.sub(r'([\\`*_{}\[\]()#+.!|~-])', r'\\\1', text)
    return text.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('@', '&#64;')


def notes(path):
    tag, _ = release_context()
    head_commit = git('rev-parse', 'HEAD')
    repository = os.environ.get('GITHUB_REPOSITORY', '')
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository):
        raise ValueError('Expected GitHub owner/repository')
    candidates = []
    for candidate in git('tag', '--merged', 'HEAD').splitlines():
        try:
            version_from_tag(candidate)
        except ValueError:
            continue
        if candidate != tag:
            candidates.append(candidate)
    # Use git describe's reachable-tag selection, not a lexical version sort.
    # Its default candidate search is bounded; do not promise a global closest tag.
    previous = git('describe', '--tags', '--abbrev=0', *[arg for candidate in candidates
                   for arg in ('--match', candidate)], 'HEAD') if candidates else None
    tag_ref = 'refs/tags/' + tag
    revision_range = 'refs/tags/' + previous + '..' + tag_ref if previous else tag_ref
    records = git('log', '--reverse', '--format=%H%x09%s', revision_range, '--').splitlines()
    url = 'https://github.com/' + repository
    lines = [f'# ExCamera {tag}', '',
             'Windows x64. Keep each package in its own folder.', '',
             '## Choose a package', '',
             f'- **Standalone desktop** — `ExCamera-{tag[1:]}-minimal.zip`. Run ExCamera.exe.',
             f'- **Standalone OpenXR preview** — `ExCamera-{tag[1:]}-openxr.zip`. Follow the included headset setup guide. Live headset validation is pending.',
             f'- **EMTK plugin** — `ExCamera-{tag[1:]}-emtk.zip`. Install it through a native-capable EMTK setup.',
             '- **EMTK framework companion** — `EMTK-native-b422845-win64.zip` for the stock b422845 toolkit.', '',
             '## Commit changelog', '',
             f'Commit subjects since {previous} (including direct commits and merges):' if previous else
             'Commit subjects from the initial history (including direct commits and merges):', '']
    for record in records:
        commit, subject = record.split('\t', 1)
        lines.append(f'- {markdown_text(subject)} ([{commit[:12]}]({url}/commit/{commit}))')
    if not records:
        lines.append('- No new commits since the previous tag.')
    lines += ['', 'These are commit subjects, not independently verified feature or compatibility claims.', '']
    if previous:
        lines.append(f'[Full comparison]({url}/compare/tags/{quote(previous, safe="")}...tags/{quote(tag, safe="")})')
    else:
        lines.append(f'[Full history]({url}/commits/{head_commit})')
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'Wrote {len(records)} commit entries to {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('prepare', 'verify', 'notes'))
    parser.add_argument('--local', action='store_true', help='Verify the checked-in FP_BUILD package instead of a release tag')
    variant = parser.add_mutually_exclusive_group()
    variant.add_argument('--openxr', action='store_true', help='Verify the standalone OpenXR preview package')
    variant.add_argument('--emtk', action='store_true', help='Verify the launcher-free EMTK package and write its SHA256SUMS.txt')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/release-notes.md')
    args = parser.parse_args()
    if args.local and args.command != 'verify':
        parser.error('--local only applies to verify')
    if (args.emtk or args.openxr) and args.command != 'verify':
        parser.error('--emtk and --openxr only apply to verify')
    if args.command == 'prepare':
        prepare()
    elif args.command == 'verify':
        version = header_version() if args.local else release_context()[1]
        if header_version() != version:
            raise ValueError('FP_BUILD does not match release tag')
        verify_package(version, emtk=args.emtk, openxr=args.openxr)
    else:
        notes(args.output)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, subprocess.CalledProcessError, OSError, zipfile.BadZipFile) as error:
        raise SystemExit(str(error))
