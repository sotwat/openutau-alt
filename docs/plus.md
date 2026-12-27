# OpenUtau Alt v0.1.0

[OpenUtau 0.1.577.8 Alpha](https://github.com/openutau/OpenUtau/releases/tag/0.1.577.8-alpha)（c5a847b）をベースにした非公式の派生版です。

## 0.1.577.8 Alphaから取り込んだ機能

- ピアノロールで音符にポインターを合わせて S を押すと、その位置で分割します。「ツール → 設定 → ショートカットキー」で変更できます。
- 音源一覧で種類を絞り込み、トラックから音源を解除できます。音源未選択時のサイン波再生は設定の「一般」で切り替えます。
- 設定の「表示」でトラック背景への合成進捗表示と、フォントを変更できます。
- Macの推論方式はCPUと、利用可能な場合はWebGPUを選べます。以前のCoreML設定はCPUに戻ります。モデルや端末により動作は異なります。
- JavaScript音素変換器と開発者ウインドウ、ウクライナ語対応、DiffSingerのピッチ読み込み・発音時間、ENUNUの休符処理、MusicXML読み込み、Wine起動処理などの変更を取り込みました。フィンランド語の音素変換器は重複を解消しました。

## 操作

- ピアノロールの「一括編集 → ハモリを生成…」で対象トラックを選びます。キー推定の候補を確認し、声部数と音域を設定します。新しいトラックができ、まとめて元に戻せます。
- 「表示」で再生中の音程追従とスケール強調を切り替えられます。プロジェクトのキーに対して長調・自然短音階・オフから選びます。
- 環境設定のDiffSinger欄では、高速・標準・高品質で音響・分散・音程のステップ数を 5/5/5、20/20/10、50/50/50 に変更します。モデルによって効果は異なります。
- 「ファイル → Synthesizer Vプロジェクトを書き出す」から1・2を選びます。元のUSTXを残してください。音源やすべての独自表現の再現は保証されません。
- MIDIは「ツール → DAW Integration」で接続し、空の転写先と小節範囲を選んで「転写開始」を押します。DAWの単音トラックを再生し、停止後に「ノートを追加」または「取り消す」を選びます。歌詞は別途編集します。

## 移植元と範囲

- [UtauV bf6c09f](https://github.com/emeraldsingers/UtauV/tree/bf6c09f436bc91e0285e6e426184b8864b2776e8) からキー分析、ハモリ生成とダイアログ、DIFFS ES+、DIFFS FI、KO C+V。既存のコマンド方式に合わせ、専用テストも移植しました。
- [OpenUtau Lunai 8dbc053](https://github.com/keirokeer/OpenUtau-lunai/tree/8dbc0530d9543e9b6f4ea854ba72f3e339b375e5) からJapanese+とSVP出力。音程追従、スケール、品質プリセットはAlt側で実装しました。
- [HuanMoovo c0b8ec7](https://github.com/HuanMoovo/OpenUtau/tree/c0b8ec74bc37340ba2463e18d5a7c32a93610996) から時間軸の二分探索、原音エイリアス探索の効率化、立ち絵の自動検出。高速化の倍率は測定していません。
- [irorange27](https://github.com/irorange27/OpenUtau) のMIDI転写を移植し、パート位置と早期停止の処理を修正しました。

- [HuanMoovo](https://github.com/HuanMoovo/OpenUtau) のテンポドラッグ、メイン画面のキー設定、対応レンダラーのフレーズ並列処理を移植しました。DiffSingerのセッションは直列のままです。
- [OpenUtau-Headless](https://github.com/boxboy523/OpenUtau-Headless) のCLIと [myueqf](https://github.com/myueqf/OpenUtau) のHiFiUTAUを移植しました。専用モデルは同梱していません。

## 追加操作と制限

- トラックとピアノロールのタイムラインで先頭以外のテンポマーカーを左右にドラッグできます。
- 「ツール → 設定… → ショートカットキー」で操作名やキーを検索し、入力欄に Shift+Up や Cmd+Enter のように入力します。副キーは同じ操作のもう一つの割り当てです。メインとトラックは共通で、ピアノロール、歌詞入力、音符検索、原音設定、表現グラフはそれぞれ別に設定できます。
- 「ツール → ピアノロールを分離／再結合」で別窓と下部表示を切り替えます。
- ピアノロールの「表示 → パネル配置」で、音符のプロパティとパラメーターをそれぞれ上下左右に配置したり、独立した窓として移動したりできます。
- 「ツール → 調律表を読み込む…」でScala（.scl、A4＝440 Hz基準）、AnaMark（.tun、Exact Tuningの全128音）、CSV（MIDI番号,周波数Hz、未指定音は12平均律）を読み込めます。周波数はプロジェクト内に保存されます。
- HiFiUTAUのトラックで「ツール → HiFiUTAU 第2音源…」から別のUTAU音源を選び、XSYで混合比を描きます。0で元の音源、100で第2音源です。対応する発音がない箇所は元の音源を使います。
- 鍵盤のShift＋クリックで50セント上を試聴します。一括編集から選択音符の微分音を±50セントずつ変更します。
- DiffSingerのLive Pitch（通常・高速）と部分ピッチ再生成はベースに存在します。一括編集から選択音符の音響リテイク、元に戻す操作、リテイク保護を使えます。保護はLive Pitchとリテイクで対象から外す機能です。手動編集は可能です。テイクIDと保護状態はUSTXに保存します。音声自体はキャッシュに依存するため、削除後や別端末での完全再現にはWAVも保存してください。
- 「ツール → Singer Hub」は開いた時にLUNAIの一覧を取得します。規約確認後にZIPを取得し、トラック画面にドロップします。自動インストールや自動更新は行いません。
- 画面なしの書き出しはアプリ内実行ファイルの引数に `render --project 元.ustx --output 新規.wav` を渡します。`list-singers` で導入済みの音源を表示します。
- 外部推論は既定で無効です。環境変数 `OPENUTAU_PLUS_KSERVE_PORT` を明示したプロセスだけが、DiffSingerの音響モデル入力をループバックのKServe V2互換サービスへ渡します。接続先は `http://127.0.0.1:ポート/v2/models/音響モデルのXXH64小文字16桁/infer`。FP32の出力形状は [1または3, フレーム数, メル次元] です。接続先のモデルとローカルモデルは同一にしてください。キャッシュ済みのデータは再推論しません。別マシンを使うには利用者が管理するトンネルが必要です。

## 検証範囲

- Apple Silicon Macで本体、専用USTX、AU検証（`auval -v aumu OuBg OuBr`）、CLAPとVST3のロード、WebGPU（DiffSingerピッチモデル読み込み）、macOSセットアップZIPの検証（署名・新規導入・再導入バックアップ・ロールバック・改ざん拒否・設定保持）を確認。0.1.577.8 Alphaベースの完成版とLogic Pro 13.0.1（48 kHz・24ビット・オフラインバウンス）で、AU 2本構成（DiffSinger＋UTAU混在）の同時バウンス・保存・両アプリ終了・Logic単体再起動後のビット完全復元（保存前後相関 `1.0`・PCM SHA-256一致・2トラック線形フィット `[1.0000024, 1.0000004]`・誤差 `0.000368`）、再接続後の歌詞・音程・テンポ変更と再転送（変更後線形フィット `[1.0000027, 1.0000004]`・誤差 `0.000367`・旧音声比誤差 `0.4877`）、128 MiB超（140.00 MiB / `146,800,640` bytes）の音声保存・単体再起動復元（エラーなし、`0/60/120/180秒` 相関 `0.999999999969` 以上・遅延 `0 smp`）、別プロジェクト間の分離（B↔B `0.999999999845`・A↔A `1.0`・A↔B `0.0388`）、AU Cocoa UIの接続・リレー表示・トラック同期と停止中のパラメーター反映を確認しました。Synthesizer V Studio ProでSV1向けSVPの5音を確認し、SV2形式は再読み込みテストのみ実施しています。
- GitHub Actions（Windows x64・macOS arm64・Linux x64）でC++ブリッジのビルド・テスト（142/142）・Steinberg VST3バリデーター、公式0.1.577.8 Alphaソースへのパッチ適用、`OpenUtau.UiTest`、`OpenUtau.Test`（主要機能・ENUNU実サーバー未起動1件スキップ）、実ネイティブ`bridge-host`とのライブ`DawIntegration`、本体publish・主要ネイティブライブラリ存在確認・`--help`起動を確認しています。macOSでは加えてネイティブ中継テストとピンチ補助の回帰テスト（保存パネル100回）を実行しています。
- WindowsとLinuxの配布ZIP（x64・ARM64）はクロスビルドです。実行ファイルとライブラリのCPU種別、プラグインのエクスポート、VST3バンドル配置（Windows ARM64は `Contents/arm64-win/`）、ZIPの整合性を検査しました。物理Windows・Linux端末でのGUI起動とDAW内動作は未確認です。LinuxのBridgeは専用GUIを持たず、ホストのパラメーター操作を使います。Apple Silicon用の外部自動調声ツールとセットアップは含みません。
- macOS版はアドホック署名です。セットアップZIPの名前は OpenUtau-Alt で始まります。

## ビルド

サブモジュールを取得し、OpenUtauの指定コミットのクリーンな作業用コピーを OPENUTAU_SOURCE に指定します。リポジトリ直下で sh scripts/prepare_plus.sh を一度実行します。.NET 10を使い、PLUS_BUILD_DIR をリポジトリの build/plus の絶対パスにして bash scripts/publish_plus.sh に osx-arm64、win-x64、win-arm64、linux-x64、linux-arm64 のいずれかを渡します。

Macでは PLUS_BASE_ZIP に検証済みの v0.1.0 セットアップZIPの絶対パスを指定し、sh distribution/build_macos_arm64.sh を実行します。追加規格はCMakeで全ターゲットをビルドしてから sh scripts/package_macos_plugins.sh でまとめます。

Windows向けは build/llvm に LLVM-MinGW 20261215 を展開し、bash scripts/cross_windows.sh に x86_64 または aarch64 を渡します。Linux用は Zig 0.14.1を ZIG に指定し、bash scripts/cross_linux_clap.sh と python3 scripts/cross_linux_vst3.py に同じCPU名を渡します。VST3はWindows x64で取得したSDKとCMakeのソース一覧を利用します。最後に python3 scripts/package_portable.py win-x64 win-arm64 linux-x64 linux-arm64 を実行します。
