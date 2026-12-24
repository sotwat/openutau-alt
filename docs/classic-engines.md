# Classic合成エンジン

通常のUTAU音源は、トラックのレンダラーを `CLASSIC` にして歯車からリサンプラーを選ぶ。DiffSingerとCOEIROINKのレンダラーには適用しない。エンジンごとに音源との相性があり、WORLDLINE-Rより常に高音質になるとは限らない。

## Melos 0.2.0

[hifisamplerの後継Melos](https://github.com/openhachimi/hifisampler/tree/melos)をApple Siliconネイティブで使える。ニューラルボコーダーと、フレーズ全体のMel・F0接続を使う。Python、Wine、Rosettaは不要。

```sh
bash scripts/install_melos_macos.sh
```

上流のmacOS arm64版をSHA-256で検証し、`~/Library/OpenUtau/Engines/Melos-0.2.0`へ導入する。AUアプリ本体、既存プロジェクト、トラック設定は変更しない。既存ファイルの上書きを避け、ResamplersとWavtoolsにはリンクを置く。公開AU ZIPにはモデルを同梱しない。

OpenUtau AUでCLASSICの歯車を開き、リサンプラーを `melos` にする。歯車を開くとエンジン一覧が再読込される。Wavtoolは `convergence` でノート単位の互換モード、`melos-wavtool` でフレーズ接続モードになる。必要な拡張表現はピアノロールの表現設定から追加する。

**付属モデルは非商用条件。** エンジン本体はApache-2.0だが、AIOに含まれるOpenVPIボコーダーはCC BY-NC-SA 4.0、HN-SEP重みには別の制約がある。[上流の配布・モデル規約](https://github.com/openhachimi/hifisampler/blob/melos/README.md#distribution--model-license-terms)を確認し、商用制作に使えるエンジンとして扱わない。

## 紹介投稿の候補と選定

[投稿と返信](https://x.com/_cubialpha/status/2092659102774095891)で紹介された候補を2026-11-26に確認した。

- doppeltler 0.09：原作者配布はWindows実行形式。Apple Siliconネイティブ版を確認できず、Wine・Rosetta不要という本人の方針に合わないため未導入。
- TIPS：原作者は試験公開のβ版として配布。Windows用で、Macネイティブ版を確認できず未導入。
- Moresampler：原版はWindows向け。別開発のmoresampler2 0.2.9にはarm64版があるが、READMEに子音速度の不具合とβ段階の注意があり、今回は採用しない。
- hifisampler：Macで使えるPythonサーバー方式。今回の用途では、同リポジトリのMelosがネイティブの一式配布を提供するため、重複するPython環境を増やさずMelosを採用。
- HifiUTAU Renderer：別のOpenUtau派生版への実装。AU独自機能を保持するためアプリ全体を置き換えず、既存CLASSICの外部エンジンとして動くMelosを採用。

出典：[OpenUtauの対応エンジン一覧](https://openutau.com/Resamplers-and-Wavtools/)、[doppeltler作者配布](https://utau2008.xrea.jp/2020/engine/)、[TIPS作者配布](http://scientistb.web.fc2.com/program/)、[moresampler2](https://github.com/Astel123457/moresampler2)、[Melosリリース](https://github.com/openhachimi/hifisampler/releases/tag/v0.2.0)。
