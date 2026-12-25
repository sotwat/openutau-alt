"""Package local test candidates. No upload, installation or host registration."""
from pathlib import Path
import tempfile, shutil, subprocess, sys, hashlib, zipfile
B=Path('build')
D=Path('dist')
D.mkdir(exist_ok=True)
def run(*a):
    return subprocess.check_output(list(map(str,a)),text=True)
def add(src,dst):
    dst.parent.mkdir(parents=True,exist_ok=True)
    shutil.copy2(src,dst)
def bundle(rid,tmp):
    os,cpu=rid.split('-')
    assert os in ('win','linux') and cpu in ('arm64','x64')
    win=os=='win'
    arch='x86_64' if cpu=='x64' else 'aarch64'
    name='OpenUtau-Alt-v0.1.0-'+rid
    root=tmp/name
    app=root/'Editor'
    shutil.copytree(B/'plus'/rid,app,ignore=shutil.ignore_patterns('*.pdb','*.lib'))
    suffix='.exe' if win else ''
    launcher=app/('OpenUtau Alt'+suffix)
    (app/('OpenUtau'+suffix)).rename(launcher)
    if win:
        dml=Path.home()/'.nuget/packages/microsoft.ai.directml/1.15.4'
        add(dml/'bin'/(cpu+'-win')/'DirectML.dll',app/'DirectML.dll')
        for f in ['LICENSE.txt','ThirdPartyNotices.txt']:add(dml/f,root/'Licenses'/('DirectML-'+f))
    base=B/('w-'+arch)/'assets' if win else B/('l-'+arch)
    # VST3 spec uses arm64-win on Windows ARM64 and uname machine (aarch64/x86_64) on Linux.
    platform='arm64-win' if win and cpu=='arm64' else arch+'-'+os
    binary='OpenUtau Bridge'+('.vst3' if win else '.so')
    vst=root/'VST3/OpenUtau Bridge.vst3/Contents'/platform/binary
    clap=root/'CLAP/OpenUtau Bridge.clap'
    add(next(base.glob('VST3/*/Contents/*/*.vst3')) if win else base/binary,vst)
    add(next(base.glob('CLAP/*.clap')) if win else base/clap.name,clap)
    for plugin,entry in [(vst,'GetPluginFactory'),(clap,'clap_entry')]:
        if not win:
            assert ' U _Z' not in run(B/'llvm/bin/llvm-nm','-D','-u',plugin)
            subprocess.run([B/'llvm/bin/llvm-strip','--strip-debug',plugin],check=True)
        exports=run(B/'llvm/bin/llvm-readobj','--coff-exports' if win else '--dyn-symbols',plugin)
        assert 'Name: '+entry in exports
        if not win and plugin==vst:assert 'Name: ModuleEntry' in exports and 'Name: ModuleExit' in exports
    for file in [launcher,vst,clap]+([app/x for x in ['DirectML.dll','worldline.dll','onnxruntime.dll','SDL3.dll','libSkiaSharp.dll']] if win else [app/x for x in ['libworldline.so','libonnxruntime.so','libSDL3.so','libSkiaSharp.so']]):
        assert arch in run(B/'llvm/bin/llvm-readobj','--file-headers',file).lower(),file
    for lic in [Path('LICENSE'),Path('distribution/OPENUTAU_LICENSE.txt'),*Path('libs').glob('*/LICENSE*'),B/'w-x86_64/cpm/vst3sdk/LICENSE.txt']:
        add(lic,root/'Licenses'/((lic.parent.name or 'Bridge')+'-'+lic.name))
    steps=('ZIPをユーザーフォルダー内の書き込み可能な場所に展開し、Editor 内の OpenUtau Alt.exe を起動します。フォルダーは丸ごと保管してください。\nVST3 は OpenUtau Bridge.vst3 フォルダーごと %LOCALAPPDATA%\\Programs\\Common\\VST3 にコピーします。CLAP の場合は .clap ファイルを %LOCALAPPDATA%\\Programs\\Common\\CLAP にコピーします。' if win else
           'デスクトップ環境でZIPを展開し、Editor 内の OpenUtau Alt を実行します。実行権限が外れた場合は展開先で chmod +x "Editor/OpenUtau Alt" を実行します。\nVST3 は OpenUtau Bridge.vst3 フォルダーを ~/.vst3 に、CLAP は .clap ファイルを ~/.clap にコピーします。このビルドのBridgeはDAW標準のパラメーター画面を使います。')
    (root/'README.txt').write_text('OpenUtau Alt '+rid+' 非公式・実機未検証\n'+steps+'''
DAWが対応する形式を1つ選んでください。フォルダーがなければ作成し、必要に応じてDAWの検索先に追加して再スキャンします。
専用のテスト曲でOpenUtau Bridgeを音源トラックに挿し、両方のテンポを揃えます。OpenUtau Altの「ツール」→「DAW Integration」でRefresh、該当するBridgeを選びConnectを押します。Logic用の説明はMac専用です。
「ツール → 設定… → ショートカットキー」で操作名を検索し、Ctrl+Enter などを入力してキーを変更できます。
歌声ライブラリは別途必要です。Apple Silicon版専用の外部自動調声ツール、AU、セットアップ、MCP、自動更新は含みません。制作データのコピーでお試しください。
ベースはOpenUtau 0.1.577.8 Alpha。UtauVからハモリ生成と音素変換、OpenUtau LunaiからSVP出力とJapanese+、irorange27の派生版からMIDI転写を移植しています。
https://github.com/openutau/OpenUtau
https://github.com/emeraldsingers/UtauV
https://github.com/keirokeer/OpenUtau-lunai
https://github.com/irorange27/OpenUtau
ショートカット変更、テンポのドラッグ、並列レンダリング、テンポ・拍子の検索と立ち絵の自動検出は https://github.com/HuanMoovo/OpenUtau から移植しています。
ヘッドレス書き出しは https://github.com/boxboy523/OpenUtau-Headless 、HiFiUTAUは https://github.com/myueqf/OpenUtau を基にしています。HiFiUTAUの専用モデルは含みません。
''',encoding='utf-8-sig')
    z=D/(name+'.zip')
    with zipfile.ZipFile(z,'w',zipfile.ZIP_DEFLATED,compresslevel=4) as out:
        for f in root.rglob('*'):
            if f.is_file():out.write(f,f.relative_to(tmp))
    with zipfile.ZipFile(z) as archive: assert archive.testzip() is None
    z.with_suffix('.zip.sha256').write_text(hashlib.sha256(z.read_bytes()).hexdigest()+'  '+z.name+'\n')
    print(z,flush=True)
for rid in sys.argv[1:]:
    with tempfile.TemporaryDirectory() as tmp:bundle(rid,Path(tmp))
