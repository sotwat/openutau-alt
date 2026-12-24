"""Verify a built setup archive without changing the logged-in user's installation."""
import json
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import zipfile

def main():
    archive = Path(sys.argv[1]).resolve()
    with zipfile.ZipFile(archive) as package:
        for info in package.infolist():
            if info.filename.startswith('__MACOSX/') and not info.is_dir():
                assert b'com.apple.cs.CodeDirectory' in package.read(info), info.filename
            assert not info.filename.endswith(('/.DS_Store', '/SETUP-SHA256.txt'))
    with tempfile.TemporaryDirectory(prefix='openutau-setup-') as tmp:
        root = Path(tmp)
        subprocess.run(['ditto', '-x', '-k', str(archive), str(root)], check=True)
        setup = next(root.glob('*/セットアップ.app'))
        subprocess.run(['codesign', '--verify', '--deep', '--strict', str(setup)], check=True)
        resources = setup / 'Contents/Resources'
        info = plistlib.loads((resources / 'payload/OpenUtau.app/Contents/Info.plist').read_bytes())
        au_info = plistlib.loads(
            (resources / 'payload/OpenUtau Bridge.component/Contents/Info.plist').read_bytes())
        component, = au_info['AudioComponents']
        assert (component['type'], component['subtype'], component['manufacturer']) == ('aumu', 'OuBg', 'OuBr')
        assert component['sandboxSafe'] is False
        assert component['resourceUsage']['network.client'] is True
        symbols = subprocess.check_output(['nm', '-gU', str(
            resources / 'payload/OpenUtau Bridge.component/Contents/MacOS/OpenUtau Bridge')], text=True)
        assert '_' + component['factoryFunction'] in {line.split()[-1] for line in symbols.splitlines() if line.strip()}
        extensions = {ext for item in info['CFBundleDocumentTypes'] for ext in item['CFBundleTypeExtensions']}
        assert extensions == {'ust', 'ustx', 'mid', 'midi'}
        assert info['CFBundleDisplayName'] == 'OpenUtau Alt'
        assert info['CFBundleVersion'] == '0.1.576.16'
        assert (resources / 'payload/OpenUtau.app/Contents/MacOS/openutau-register-files').exists()

        chiaki = resources / "payload/OpenUtau.app/Contents/Resources/Vocoders/chiaki_vocoder_2026.11.1"
        for name in ("vocoder.yaml", "chiaki_vocoder_2026.11.1.onnx", "LICENSE", "NOTICE.txt"):
            assert (chiaki / name).is_file(), name

        tuning = resources / 'payload/OpenUtau.app/Contents/Resources/AutoTuning'
        for name in ('apw-arm64', 'enu.py', 'run.sh', 'requirements.txt', 'OpenHSP-LICENSE.txt'):
            assert (tuning / name).is_file(), name
        assert 'arm64' == subprocess.check_output(['lipo', '-archs', str(tuning / 'apw-arm64')], text=True).strip()
        with (resources / 'SHA256SUMS').open() as manifest:
            assert 'AutoTuning/enu.py' in manifest.read()
        home = root / 'home'

        prefs = home / 'Library/OpenUtau/prefs-plus.json'
        prefs.parent.mkdir(parents=True)
        official = prefs.with_name('prefs.json')
        official.write_bytes(b'{"official":true}')
        assert info['CFBundleIdentifier'] == 'io.github.sotwat.openutau-plus'
        prefs.write_text(json.dumps({'Channel': 'stable', 'Beta': True, 'UserSetting': 42}))
        singer = home / 'Library/OpenUtau/Singers/keep.txt'
        singer.parent.mkdir(parents=True)
        singer.write_text('user data')
        env = dict(os.environ, OPENUTAU_INSTALL_HOME=str(home), OPENUTAU_INSTALL_TEST='1')
        command = ['/bin/sh', str(resources / 'install.sh')]
        for n in range(2):
            env["OU_CHECK_UPDATE"] = env["OU_ENABLE_MCP"] = str(n)
            result = subprocess.run(command, env=env, capture_output=True, text=True)
            assert official.read_bytes() == b'{"official":true}'
            assert result.returncode == 0, result.stdout + result.stderr
            plugin = home / 'Library/OpenUtau/Plugins/OpenUtau.Plugin.McpBridge.dll'
            assert plugin.exists() == bool(n)
            update = home / 'Library/LaunchAgents/moe.kakaru.openutau-au-update.plist'
            assert update.exists() == bool(n)
        assert plistlib.loads(update.read_bytes())['ProgramArguments'][1] == 'v0.1.0'
        assert json.loads(prefs.read_text()) == {'Channel': 'alpha', 'Beta': False, 'UserSetting': 42}
        assert plugin.read_bytes() == (resources/'payload'/plugin.name).read_bytes()
        assert not list((resources / 'payload').glob('*.zip'))
        assert not list((resources / 'payload').rglob('*Qa15*'))
        assert [p.name for p in setup.parent.glob('README*')] == ['README.txt']
        guide = (setup.parent/'README.txt').read_text()
        assert 'OpenUtau Alt' in guide and 'このまま開く' in guide
        assert all(s not in guide for s in ('音源同梱版', 'Plus', 'README.pdf', ' ページへ'))
        assert (setup.parent/'MCP-source.zip').is_file()
        assert (setup.parent/'MCP-LICENSE.txt').is_file()
        subprocess.run([str(resources/'payload/ou-update'),'--test','v0.1.0'],check=True)
        assert singer.read_text() == 'user data'
        agent = plistlib.loads((home / 'Library/LaunchAgents/moe.kakaru.openutau-bridge-relay.plist').read_bytes())
        assert agent['ProgramArguments'] == [str(home / 'Library/Application Support/OpenUtau Bridge/openutau-bridge-relay')]
        assert agent['RunAtLoad'] and agent['KeepAlive']
        backups = list((home / 'Applications/OpenUtau Bridge Backups').iterdir())
        assert len(backups) == 2
        assert any((b / 'OpenUtau Alt.app').exists() and (b / 'prefs-plus.json').exists() for b in backups)
        env['OU_ENABLE_MCP'] = env['OU_CHECK_UPDATE'] = '0'
        subprocess.run(command,env=env,check=True,capture_output=True)
        assert not plugin.exists() and not update.exists()
        assert not (home/'Library/Application Support/OpenUtau Bridge/ou-update').exists()
        assert singer.read_text() == 'user data'
        before = prefs.read_bytes()
        relay = resources / 'payload/openutau-bridge-relay'
        with relay.open('ab') as f:
            f.write(b'tampered')
        result = subprocess.run(command, env=env, capture_output=True, text=True)
        assert result.returncode != 0 and 'Package verification failed' in result.stderr
        assert prefs.read_bytes() == before
        assert len(list((home / 'Applications/OpenUtau Bridge Backups').iterdir())) == 3
        env.pop('OPENUTAU_INSTALL_TEST')
        result = subprocess.run(command, env=env, capture_output=True, text=True)
        assert result.returncode != 0 and 'only supported for tests' in result.stderr
    print('PASS: archive signature, fresh install, reinstall backups, user data, agent, tamper rejection, test-home guard')


if __name__ == "__main__":
    main()
