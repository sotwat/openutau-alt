"""Check the local release set, including the two macOS archives."""
from hashlib import sha256
from pathlib import Path
import sys
from zipfile import ZipFile


def verify(path):
    checksum = path.with_suffix('.zip.sha256').read_text().split()[0]
    assert sha256(path.read_bytes()).hexdigest() == checksum, path
    with ZipFile(path) as archive:
        assert archive.testzip() is None, path
        files = [item for item in archive.infolist() if not item.is_dir()]
        guides = []
        signatures = 0
        for info in files:
            name = info.filename
            if name.startswith('__MACOSX/'):
                assert path.name.endswith('-setup.zip'), name
                assert b'com.apple.cs.CodeDirectory' in archive.read(info), name
                signatures += 1
                continue
            assert name.startswith(path.stem + '/'), name
            assert not name.endswith(('/.DS_Store', '/SETUP-SHA256.txt', '.pdb', '.pyc')), name
            if Path(name).name.lower().startswith('readme'):
                guides.append(name)
        assert guides == [path.stem + '/README.txt'], guides
        text = archive.read(guides[0]).decode('utf-8-sig')
        assert 'OpenUtau Alt' in text and 'Plus' not in text, path
        assert 'README.pdf' not in text and 'README.md' not in text, path
        if path.name.endswith('-setup.zip'):
            assert text == Path('distribution/README.txt').read_text()
        print(f'{path.name}  files={len(files)-signatures}  signatures={signatures}')


if __name__ == '__main__':
    prefix = Path(sys.argv[1])
    for suffix in ['macos-arm64-setup', 'macos-arm64-plugins', 'win-x64', 'win-arm64', 'linux-x64', 'linux-arm64']:
        verify(prefix.parent / f'{prefix.name}-{suffix}.zip')
