# AstroStudio 開発者向けメモ

[English](en/DEVELOPMENT.md) | **日本語**

設計（処理フローとコンポーネント）、テスト、他の OS への移植の予定です。

## 処理フロー（コンポーネント）の設計

すべての機能（読み込み・マスター作成・補正・保存、今後のコンポジットや後処理）は **コンポーネント** として
実装し、**処理フロー** に好きな順で並べて実行します。各ステップはチェックで無効化できます。

* **Context コンポーネント**（⚙）… 全体に対して1回実行（ファイル読み込み、マスター作成、保存、今後の位置合わせ・スタック）
* **Transform コンポーネント**（▦）… 1枚の画像に対する処理。スタック前は全ライトに、スタック後（または
  「単一画像読み込み」の後）は結果画像に適用されます。連続する Transform は融合され、各フレームの
  読み込み・保存は1回で済みます

UI はコンポーネントのパラメーター定義から自動生成されるので、新機能を追加しても UI コードは不要です。

標準のフロー：

```
1. ファイル読み込み            ⚙
2. マスターバイアス作成        ⚙
3. マスターダークフラット作成  ⚙
4. マスターダーク作成          ⚙
5. マスターフラット作成        ⚙
6. ダーク減算                  ▦  ┐
7. フラット補正                ▦  ├ 1フレームずつまとめて処理
8. ホット/クールピクセル除去   ▦  ┘
9. マスター保存                ⚙
10. フレーム保存               ⚙
```

### 計算式

```
マスターフラット F = combine_i( s_i · (Flat_i − Offset) )  … s_i: 各フラットの明るさを揃える係数
                 F ← F / median_c(F)                     … c: CFAの色（R/G/B）ごと
校正後ライト    L' = (L − k·D + pedestal) / F             … D: マスターダーク（バイアス込み）
                 （「バイアスを引いて保持」時は L − B − k·D）
```

### データの約束事

* 画素は float32、16bit ADC のフルスケール = 1.0（校正後は負値も保持し、途中でクリップしない）
* ベイヤー配列名はデータの1行目・1列目から見た並び（FITS はファイルの行順のまま、RAW はセンサーの向きのまま回転しない）
* メモリ上限（既定：自動＝搭載メモリの60%、ただしシステム用に4GB以上残す）を超えた分だけ、出力フォルダ内
  `_astrostudio_work/` に一時保存

### 大量フレーム（200枚以上）の扱い

マスター作成（今後のライトのスタックも同じ）は **FrameStack** に集めてから合成します。

1. **並列デコード**：RAW/FITS を複数スレッドで同時に展開（LibRaw は1ファイル1スレッドのため）
2. **メモリ優先**：メモリ上限に入る枚数はメモリに保持。センサーの16bitデータは **16bit のまま無劣化で保持**
   （float の半分。4500万画素で約90MB/枚）
3. **入りきらない分だけ一時ファイル**：ヘッダーなしの生データを1回だけ書き出し
4. **ストリップ合成**：画像を横帯に分け、一時ファイルからは必要な行だけを読み込んで合成
   （読み込みバッファは最大512MB。枚数が増えても使用メモリは一定）
5. フラットのオフセット（ダークフラット/バイアス）は読み込み時に引くので、16bit 保持のまま扱えます

ライトの補正は、次のフレームを裏で先読み・デコードしながら1枚ずつ処理し、メモリに入らない分は
裏で書き出します。メモリ・一部一時ファイル・すべて一時ファイルのどの場合も結果はビット単位で一致します（テストで確認）。

### コンポーネントの追加方法

```cpp
class MyTransform : public Component {
public:
    using Component::Component;
    void prepare(ProcessContext& ctx) override { /* 準備。不要なら active = false */ }
    void apply(Image& img, ProcessContext& ctx) override { /* 画像を処理 */ }
};

void registerMyComponents(Registry& r) {
    ComponentInfo i;
    i.id = "color.debayer";  i.name = "カラー現像";  i.category = "現像";
    i.kind = ComponentKind::Transform;
    i.params = { paramEnum("method", "方式", {{"bilinear","バイリニア"},{"vng","VNG"}}, "vng") };
    registerComponent<MyTransform>(r, i);
}
// Registry.cpp の Registry::instance() に registerMyComponents(reg); を追加
```

名前・ラベル・説明は日本語で書き、実行時に翻訳します。英語を `tools/i18n/core_en.tsv` に足して
`python3 tools/i18n_core.py table` を実行します（`python3 tools/i18n_core.py check` で足りないものを表示。CI でも検査します）。


## テスト

コアは CMake 単体でビルド・テストできます（macOS / Linux / Windows）。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/core_tests
```

`Tests/CoreTests/core_tests.cpp` はバイアス・ダーク電流・アンプグロー・ホットピクセル・周辺減光・ゴミの影・
宇宙線を含む合成ベイヤーフレームを 16bit FITS で生成し、C API から標準フローを実行して次を確認します。

* 周辺減光・ゴミの影・アンプグローが 3〜4% 以内に平坦化される／フラットを無効にするとゴミの影が残る
* ホットピクセルが残らない、マスターダークで宇宙線が除外される、マスターフラットが色ごとに 1.0
* メモリ処理と作業ファイル処理の結果が完全一致、FITS 往復、JSON 往復、キャンセル、サイズ不一致エラー
* 孤立点検出で星の芯を消さずにホットピクセルだけ除去する
* FrameStack の全保持方式（float／16bit／一時ファイル／混在／1行ずつのストリップ）× 全合成方法 × 正規化の有無で結果が完全一致
* 拡大表示：等倍描画が画素値どおり、拡大部分と全体表示が同じストレッチで一致、ベイヤーのスーパーピクセル色、切り出しのベイヤー配列
* 選択マスク：マスク内だけ処理され「マスク解除」後は全体に適用、調整ウィンドウのプレビュー（マスク付き）がシーケンスと一致、
  フル解像度の切り出し＋処理がシーケンスの結果と一致、統計を使う処理は画像全体の統計を使う
* 途中までの実行でスタック済み画像を再利用（ファイルは保存しない）、スタック前の設定を変えると再利用しない
* TIFF：libtiff の LZW＋予測ファイル、自前の 8/16bit、単一画像読み込みの階調判定（開発時に tifffile・Pillow で
  318 通りの形式を照合済み）
* カブリ補正（背景のむら 0.066→0.0007、星雲は保持）、拡大表示の切り出しとシーケンスの一致（カブリ補正 0.0005 以内、LHE 完全一致）、
  Arcsinh（色の順序・単調）、マスクストレッチ（背景が目標どおり、明るい画素が通常のストレッチの 1/27）、LHE（局所コントラスト 1.6 倍）、
  HDR（中心部 0.95→0.37、背景は不変、細部の比率を保持）
* グループ4：星像 FWHM 3.56 px → シャープ 2.78・スターシャープ 2.72・デコンボリューション 2.15（星の光量 ±5% 以内、背景不変）、
  ウェーブレットの強調でノイズは増えない、微光星 2.2 倍・明るい星 1.0 倍、青ハロの青の過剰分 0.049→0.000
* 合成：比較明・比較暗・加算・加算平均・加重平均（露出時間・指定）、動体除去、モーション合成、被写界深度合成（両側とも合焦）、
  平行移動の推定（12.6, 1.5 px → 12.601, 1.500）、位置合わせ付き平均、超解像合成（1枚の拡大より誤差 27% 減）
* ステップ5：ピクセル演算（式の誤りの検出、演算子の優先順位、位置・統計が切り出しと画像全体で一致）、
  スナップショットとイメージブレンド（通常 50%・乗算・スクリーン・差・輝度、プレビューでの位置、ファイル、スナップショットがない場合のエラー）、
  スマート補修（軌跡 0.9 → 誤差 0.0002・ノイズ 0.0098〔周りは 0.010〕、マスクの中での補修）、
  ピクセルマッピング（ベイヤーのダークからホットピクセルと欠陥列を検出して補正、マップの保存と読み込み、クリックした画素）、
  チャンネル合成（ずらした R・G・B を星で位置合わせ、背景をそろえる、LRGB、SHO・HOO の配合）
* マスク：楕円（内側・外側・ぼかし・回転）、矩形（反転・強さ）、線形グラデーション、ブラシ（塗る・消す）、
  拡大表示の切り出しと画像全体で完全一致、プレビューとの差 0.017、マスクの中だけ露出 +1 EV
* 合成の範囲マスク：空だけ比較明合成（星の光跡 0.90）、地上は 4 枚の平均（車の光 0.303＝平均どおり、ノイズ 0.020→0.0099）／最初のファイル
* タイムラプス：表示用の階調（18% グレー→0.461、ハイライトは飽和させずに色相を保持、2 回目は変化なし）、
  1 フレームの描画（切り抜き＋192×108、露出 +1 EV で明るさ ×2.00）、RAW の現像（黒・白レベルと撮影時のホワイトバランスでグレーが 0.400、
  縮小現像の大きさの記録、現像済みの画像からの再描画）、縮小（面積平均）・拡大（バイキュービック）、16 bit 入力・8 bit BGRA 出力、
  光跡（伸び続ける・マスクの外には付かない・最近 3 フレーム・半分ずつ消える）、区画ごとの明るさ（明るい点を除いて 0.1・0.4）、
  区画ごとの露出マップ（区画の中心で ±1 EV、間はなめらか）
* 切り抜き・回転：初期値で変化なし、範囲と大きさ、90° 回転（画素が完全一致）、反転、傾き補正で中心が保たれる
* 書き出し：FITS 8/16/32/-32/-64 bit の往復、TIFF 32bit 浮動小数点の往復、AstroStudio 形式の保存と読み込み（壊れたファイルはエラー）
* レイヤー：比較（明）で明るい方・比較（暗）50% の値、大きさの違う画像の重ね合わせ、拡大表示の切り出し同士が画素ごとに重なること、
  レイヤーの画像を AstroStudio ファイルに保存して読み戻せること、レイヤーマスク（内側だけ・不透明度と組み合わせ・大きさの違うレイヤー）
* 点検：RAW の黒レベル（ホワイトバランス後も黒は黒）、FITS の黒・飽和レベルと NaN、9 種類の処理で拡大表示＝適用結果、
  星マスクの編集中の表示、プレビューの統計＝画像全体、色収差「補正しない」、モノクロのメッセージ、RAW のピクセル演算、RAW の加算合成、
  青ハロ除去（青みがかった空：円盤の中の空 0.2003→0.1996、青い星の B/G 1.380→1.380、明るい青い星のまわり B/G 1.31→1.29、ハロ 0.038→0.001、
  横のにじみ 0.126→0.010。以前は空 0.20→0.15・青い星 1.38→1.00）
* すべての画像処理を NaN（位置合わせ後の画像の端）を含む画像・ごく小さい画像に適用してクラッシュしないこと
  （AddressSanitizer でメモリの範囲外アクセスがないことも確認）
* 基本補正：6500 K で変化なし、色温度の向き（3200 K で R/B 0.20、9000 K で 1.50）と色かぶり、明るさの保持、
  彩度 +50 で 1.5 倍・自然彩度は淡い色 1.38 倍／鮮やかな色 1.01 倍、霞の除去（コントラスト 0.17→0.51）、明瞭度、
  露出 +1 EV で 2 倍、コントラスト、白・黒・ハイライト・シャドウ、レンズ補正（恒等・たる型補正の向き・周辺光量・切り出しとの一致）、
  倍率色収差の自動補正（R−G のずれ 0.51→0.004 px、B−G 0.34→0.009 px）、紫フリンジの除去
* ノイズ低減（ノイズ 0.010→0.003、星はほぼ保持。カラーノイズ 0.028→0.011 で星の色 103%・明るさ 99% を保持）、星によるカラーキャリブレーション（R/G 1.30→1.00、B/G 0.70→1.00）、
  背景ニュートラル化、SCNR、色相補正、Lab（恒等・無彩色）、マトリクス
* 月・惑星：SER・AVI の書き込みと読み込みの往復（モノクロ 8 bit・ベイヤー 12 bit と時刻・RGB）、良さの順位（相関 > 0.9）、
  重ねた像が最良の 1 枚の半分以下の誤差、合わせる点の配置、アプリが渡すフレーム（C API のコールバック）、ウェーブレット（倍率 1 で恒等・シャープに）、RGB のずれ補正
* ライブスタック：上の合成シーケンス（ダーク・フラット・回転・人工衛星・雲・風・空の明るさ）、ベイヤー、C API とファイル、処理中のリセット
* カメラ：シミュレーター（撮影・ダーク・追尾・マスターダーク）、偽の INDI サーバー（一覧・設定・撮影・FITS の受け取り）、偽の SDK（`Tests/FakeSdk`：Player One・QHY・SVBONY・ToupTek）、
  偽の Alpaca サーバー、偽の ASCOM ドライバー（Windows の CI。`install_fake_ascom.ps1`）。カメラだけ試すには `ASTRO_TEST_ONLY=cameras`
* 極軸合わせ：天の極付近の解析（画角不明・鏡像・狭い画角・極が画面外・南半球・誤って解けないこと）、赤経軸、高度・方位のずれ（大気差あり・なし）、ドリフト（子午線・東、大気差）
* 10 bit の動画のフレーム（Y'CbCr の往復 0.002 以内・黒 64／白 940・灰の色差 512、ARGB 16 bit）、RAW（DNG）に入ったプレビューの JPEG と向き
* 調整のちらつき防止：写真ごとの測定値の記録（名前と数）、なめらかにした値で描くとちらつきが 1/3 以下、与えた値と記録の両方、
  測定のない写真は近くの写真の値・数の違う測定は除く、C API（JSON）、どの処理が画像全体を測るか（試験画像で判定）、GPU（参照デバイス）でも同じ測定値
* 言語：コンポーネント・パラメーター・メッセージの英語、組み立てたメッセージ（`as_set_language`）

大量フレームのテスト（ダーク・フラット・ライト各N枚＋ダークフラット、メモリ／混在／一時ファイルの3通りで実行し結果を比較）：

```bash
./build/stack_stress 200 2000 1500      # 枚数 幅 高さ [作業フォルダ]
./build/stack_stress 20 8192 5464       # 4500万画素相当
./build/stack_stress stack 200 2000 1500  # 位置合わせ＋スタック（回転・移動するライト200枚）
```

CI（`.github/workflows/ci.yml`）は push のたびにビルドとテストをします：Linux（コアのテスト・翻訳の検査・Qt のアプリを
英語と日本語で起動して画面を撮る）、Windows（Visual Studio 2022・コアのテスト・Qt のアプリの起動と、Artifacts
**AstroStudio-windows-x64** への配布用フォルダ）、macOS（コアのテストと Xcode でのアプリのビルド）、Android（APK を
Artifacts **AstroStudio-android-arm64** に）、iPhone・iPad（SwiftUI のアプリをシミュレーターと実機（署名なし）でビルドし、
シミュレーターで画面を撮る）。Linux ではスマートフォンの大きさの画面も撮ります。

## 移植の計画

画面は OS ごとに作り直し、画像処理はすべて今の C++ コア（`Sources/AstroCore`、C API は `include/AstroCore.h`）を
そのまま使います。macOS は今の SwiftUI 版を続け、ほかの OS は **Qt 6**（C++）の 1 つの画面で作ります。

| 順番 | 対象 | 内容 | 状態 |
|---|---|---|---|
| 1 | Intel Mac | LibRaw をソースから両対応で作る（`tools/build_libraw.sh`）、両対応のアプリ（`tools/build_mac_app.sh`）、Intel Mac の GPU の選び方 | 済（2026-12-05） |
| 2 | Windows（Visual Studio） | コアを MSVC でビルド（カメラの通信は Winsock、ZWO の SDK は LoadLibrary、パスは UTF-8 → `_wfopen`）、vcpkg で LibRaw・zlib、Qt 6 の画面（`apps/qt`） | 進行中：画像処理の画面まで（2026-12-06） |
| 3 | Linux | Windows と同じ Qt 6 の画面。CI（Ubuntu 24.04、Qt 6.4）でビルドと起動を確認 | 進行中：Windows と同時 |
| 4 | Windows・Linux の残りの画面 | 画像の調整 → 月・惑星 → タイムラプス（動画の書き出し：Media Foundation／ffmpeg）→ ライブスタック・極軸合わせ（ZWO の Windows 用 SDK、INDI） | すべての画面（2026-12-12）、画像の調整のレイヤー・撮影場所の地図（2026-12-19） |
| 5 | iPhone・iPad・Android | iPhone・iPad は Mac と同じ SwiftUI のアプリ、Android は Qt 6 の画面を、小さい画面・タッチ向けに（CI で iOS のビルドとシミュレーターの画面、APK）。載せる機能を選ぶ（例：極軸合わせ・ライブスタック・月と惑星） | 進行中：画像処理・画像の調整（2026-12-19） |

### Windows・Linux の画面（Qt 6、`apps/qt`）

* トップの `CMakeLists.txt` が Qt 6（6.4 以降）を見つけると `apps/qt` も作ります。Visual Studio では
  `CMakePresets.json` の **windows**（「フォルダーを開く」用の Ninja。VS 2022・2026 のどちらでも）・**windows-vs2026**・
  **windows-vs2022**（その版の .sln）、Linux は **linux**。vcpkg は `vcpkg.json` の `builtin-baseline`（vcpkg 2026.10.16）の版を使います
  （Visual Studio に付いている vcpkg はこれがないと動きません）
* プリセットは `VSLANG=1033`（コンパイラーの出力を英語に）にしています。日本語の Visual Studio の cl は `/showIncludes` を
  「メモ: インクルード ファイル:」と出し、Ninja がそれを読めないと、ヘッダーを変えてもそれを使うソースが作り直されず、古い
  オブジェクトが残って起動時に落ちます（`as_pipeline_create` の中など）。プリセットを使わずに構成して cl の出力が英語でないときは、
  構成の時に警告が出ます。直すには、VSLANG=1033 で **CMake のキャッシュを削除して再構成**（Visual Studio：プロジェクト →
  「CMake キャッシュの削除と再構成」）してから、すべてビルドします
* 依存：`vcpkg.json`（LibRaw・zlib、triplet `x64-windows-static-md` で exe に静的にリンク）、Qt は `QTDIR`
  （または `CMAKE_PREFIX_PATH`）。Windows ではビルドのたびに windeployqt で Qt の DLL を exe の隣にコピーします
  （`ASTRO_WINDEPLOYQT`）
* 同時に動かすコンパイラーの数は、メモリ 2 GB に 1 つ（論理コア数まで）にしています（Qt を使うソースは 1 つで 1〜1.5 GB 使い、
  8 GB の PC で 10 個同時に動くと MSVC は C1060「ヒープの領域を使い果たしました」で止まります）。変えるには
  `ASTRO_COMPILE_JOBS`（Ninja ではジョブプール、.sln では `/MP<数>`）。構成の時に「Compilers at a time: …」と出ます
* 構成：
  * `src/CoreBridge` … C API の包み（処理の一覧 `Catalog`、画像 `ImageHandle`：表示用の引き伸ばしと縮小画像）
  * `src/ProcessingModel` … 処理フローの画面の状態（macOS の `StudioModel` と同じ動き。実行は別スレッド、
    進み具合は 50 ms ごと、設定は QSettings に保存）。QML からは `Studio`
  * `src/ImageView` … 拡大縮小できる画像の表示（縮小画像をすぐ描き、拡大したら見えている部分だけを
    `as_image_render_region` で別スレッドで描いて重ねる）。QML からは `AstroImageView`
  * `src/I18n` … 言語（macOS 版と同じく日本語の文字列がキー。英語は `Localization_en.inc`）。QML では `I18n.t("…")`、C++ では `L("…")`
  * `src/AdjustModel` … 画像の調整（macOS の `WorkspaceModel` と同じ動き：履歴はマスクが中の処理を持つ木、処理を選ぶと
    「設定中の処理」になり適用・キャンセル・再調整。書類と処理セットは macOS 版と同じ JSON）。QML からは `Adjust`
  * `src/Icon` … 線のアイコン（24 単位の SVG のパスの文字列を自前で読んで QPainter で描く。色を自由に付けられ、追加の Qt モジュールは不要）。
    処理ごとのアイコンは macOS 版の `componentIcon` と同じ選び方
  * `src/ParamStore` … 履歴の外の設定（合成・チャンネル合成のダイアログ）。`ParamEditor` がそのまま使えます
  * `src/TimelapseCore` … タイムラプスのプロジェクト（macOS の `TimelapseProject.swift` の移植：.astrotl の JSON、キーフレームの補間、
    明るさの計算（Holy Grail・Auto Transition・デフリッカー）、動画の大きさと長さ）。`src/TimelapseModel` が画面の状態
    （測定・プレビュー・動画プレビュー・書き出しは別スレッド、調整のちらつき防止は `TimelapseAdaptive.swift` の移植）。QML からは `Timelapse`
  * `src/VideoWriter` … 動画の書き出し：Windows は Media Foundation（`IMFSinkWriter`、H.264・HEVC、HEVC 10 bit は P010）、
    MOV・ProRes と Linux は ffmpeg（標準入力に生の画素を送る）、連番 TIFF 16 bit・PNG・JPEG。`src/Exif` … 写真の撮影データ（露出・時刻）
  * `src/Camera` … カメラ（コアの ZWO・Player One・INDI・シミュレーター：一覧・接続・設定・露出）。`src/LiveStackModel`（QML の `Live`）・
    `src/PolarAlignModel`（`Polar`、画像は `image://polar/…`）が使います。`src/Sites` … 撮影場所（`Sites`、設定に保存）
  * `qml/` … 画面（Fusion スタイル、macOS 版の配色）。`Main`（左に画面の切り替え）、`ProcessingPage`（処理シーケンス・
    設定・プレビューの 3 列）、`AdjustPage`（`ToolRail`・`FunctionPanel`・`ImageOverlays`（切り抜き枠・マスクの形・ブラシ）・
    `HistoryPanel`）、`PlanetaryPage`、`TimelapsePage`（`TLFrameTable`・`TLGraph`・`TLPreview`・タブごとの `TL…Panel`）、`LivePage`（`LiveSettingsPanel`・`LiveCameraPanel`・`LiveResultsPanel`・`LiveDisplayPanel`）、`PolarPage`（`PolarImageArea`・方法ごとの `Polar…Panel`）、`ParamEditor`（パラメーターの種類ごとの入力：数値・選択・チェック・パス・ファイル一覧・
    トーンカーブ）、`CurvesEditor`・`LevelsEditor`・`TransferCurve`（macOS 版と同じ編集）
* 文字列：`python3 tools/i18n_qt.py check` で英語の漏れを検査、`table` で `Localization_en.inc` を作り直します。
  macOS 版と同じ文字列は `app_en.tsv` の英語をそのまま使い、Qt 版だけのものは `tools/i18n/qt_en.tsv` に書きます
* 確認用の環境変数：`ASTRO_SCREENSHOT=ファイル.png[:ミリ秒]`（その時点の画面を保存して終了）、`ASTRO_AUTORUN=1`
  （起動時に処理を実行）、`ASTRO_EVAL="Studio.selected = 9"`（起動後に JavaScript を実行）。`QT_QPA_PLATFORM=offscreen`
  と組み合わせると画面なしで確認でき、CI ではこれで英語・日本語の画面を撮っています（Artifacts の screenshots-*、
  `tools/check_screenshot.py` で空でないことを確認）
* 撮影場所の地図（`MapService`・`SiteMap.qml`）：地理院タイルを Web メルカトルで並べ、無いタイルは縮尺の小さいタイルを拡大します。
  QML の通信はアプリの User-Agent とディスクキャッシュ付き（`AstroNetworkFactory`）。ネットワークなしで確かめるときは
  `ASTRO_MAP_TILES=http://127.0.0.1:8765/{z}/{x}/{y}.png`・`ASTRO_MAP_SEARCH=http://127.0.0.1:8765/search` で手元のサーバーに
  向けます（検索は国土地理院と同じ GeoJSON の配列）
* Qt 6.4（Ubuntu 24.04）でも動くように、6.5 以降の機能（`loadFromModule` など）は使っていません

### iPhone・iPad（SwiftUI）

Mac と同じ `Sources/AstroStudioApp` の SwiftUI のアプリを、`AstroStudio.xcodeproj` のターゲット「AstroStudio iOS」
（`tools/generate_xcodeproj.py` が作る。iOS・iPadOS 16 以降、iPhone と iPad）でビルドします。Mac のすべての画面のファイルが
入り、Mac のウインドウは `MobileRootView` のタブ、ツールの画面の列は `ToolColumns`（Mac：HSplitView、iPad：並べる、iPhone：
1 列ずつ）です。カメラは INDI とシミュレーター（ZWO の SDK は iOS にないので、ドライバーはカメラを見つけません）。Info.plist に
ローカルネットワーク（INDI）と「写真」への追加（タイムラプスの動画）の説明を入れています。

```bash
tools/build_libraw.sh --ios      # ThirdParty/LibRaw-iOS（実機 arm64 とシミュレーター arm64・x86_64）
echo 'ASTRO_IOS_TEAM = ABCDE12345' > Config/AstroStudio.local.xcconfig   # 自分の Team ID（Git に入らない）
open AstroStudio.xcodeproj       # スキーム「AstroStudio iOS」を選び、端末を選んで実行
# 署名なしのビルドの確認（CI と同じ）
xcodebuild -project AstroStudio.xcodeproj -scheme "AstroStudio iOS" -sdk iphoneos CODE_SIGNING_ALLOWED=NO build
```

* LibRaw は `ThirdParty/LibRaw-iOS/$(PLATFORM_NAME)/lib/libraw_r.a` をフルパスでリンクします（Mac の `ThirdParty/LibRaw` の
  ものを取らないように）。ビルドの最初の「Check LibRaw (iPhone / iPad)」（`tools/check_ios_libraw.sh`）が、ないときや Mac 用の
  ときに理由と `tools/build_libraw.sh --ios` を出して止めます。別の作業コピーでは `git pull` のあとに作り直してください
* Xcode が実行先に出さない端末（Xcode 27 と iOS 16 の iPad など）：`tools/ios_device_install.sh` が端末向けにビルド・署名し、
  `build/AstroStudio.ipa` を作って、`ios-deploy`（`brew install ios-deploy`）があれば入れます。ないときは Finder の端末の画面
  （一般）か Apple Configurator に ipa をドラッグします。端末はチームに登録済み（一度 Xcode から実行したか、developer.apple.com で
  追加）であること。Xcode 27 で作ったアプリは iOS 17 より前で起動直後に閉じることがあり（Swift のランタイムの iOS 17 の部分を
  参照する。プロジェクトの設定では避けられない）、そのときは端末のクラッシュレポート（設定 → プライバシーとセキュリティ →
  解析および改善 → 解析データ → AstroStudio-…）の「Symbol not found」で確かめられます

* スキーム「AstroStudio」は Mac だけです（`SUPPORTED_PLATFORMS = macosx`）。iPhone・iPad は必ず「AstroStudio iOS」で
  ビルドします。チームを Xcode の Signing & Capabilities で選ぶと `project.pbxproj` が変わり、生成し直したプロジェクトを
  `git pull` するときにぶつかるので、Team ID（とバンドル ID）は `Config/AstroStudio.local.xcconfig` に書きます
* Mac と違うところは `Core/Platform.swift` に集め、ほかのファイルはそれを呼びます（Mac ではそれぞれが元の AppKit の呼び出し）：
  - `FilePanel.open`：Mac は NSOpenPanel、iPhone・iPad は UIDocumentPickerViewController（コピーしない）。選んだファイル・
    フォルダーは security-scoped のままアクセスを続け、ブックマークに残して次の起動でも読めるようにします（`SecurityScopes`）
  - `FilePanel.save`：Mac は NSSavePanel。iPhone・iPad はアプリの Documents に書いてから、`finish()` で「ファイルに保存」
    （書き出しのピッカー）を出します。Documents は「ファイル」App に出ます（`UIFileSharingEnabled`・`LSSupportsOpeningDocumentsInPlace`）
  - `showWindow`：Mac は `openWindow`、iPhone・iPad は `AppScreens`（タブの切り替え、処理の調整ウインドウは全画面で表示）
  - 色（`Color.astroWindowBackground` …）、カーソル・修飾キー（`PlatformCursor`・`PlatformModifiers`）、Mac にしかない
    スタイル（`checkboxToggleStyle()`・`radioGroupPickerStyle()` …）、警告（`PlatformAlert`）、JPEG・BMP（`ImageEncoding`）
* 画像の表示：Mac は `ZoomableImageView.swift`（NSScrollView）、iPhone・iPad は `ZoomableImageViewIOS.swift`。同じ
  `ViewerContent`・`DetailTile`・`ViewerController`・`CanvasTool` を使い、UIScrollView が拡大・移動し、画像はその中のレイヤー
  （概観・フル解像度の部分・マスク。比較はマスクのレイヤーで切る）、境界線とツールの描画は上の UIView に画素の座標で描きます。
  指が境界線の上か、ツールが使ったときは、その指では画像を動かしません
* 画面の並び：iPad は Mac と同じ（`ContentView` の NavigationSplitView、`WorkspaceView` の HStack）。幅が狭いとき（iPhone）は
  `CompactProcessingView`（処理フロー／設定／プレビュー）、`WorkspaceView` と `StepEditorView` は同じ部品を縦（横置きは横）に
  並べ直します（`MobileRootView.swift`）
* コア：Metal は iPhone・iPad の GPU（`MTLCopyAllDevices` は Mac だけ）。メモリは、アプリが使える量（`os_proc_available_memory`）
  から計り、自動のメモリ上限はアプリに使える量の半分です（`SystemInfo.cpp`）
* CI（`ios` のジョブ）：LibRaw を作り、シミュレーターと実機（署名なし）でビルドし、iPhone と iPad のシミュレーターで画面を撮ります
  （`tools/ios_screenshots.py`、Artifacts の screenshots-ios）。画面はアプリの起動引数で開きます：`-AstroDemoOpen ファイル`
  （画像の調整で開く）、`-AstroDemoScreen workspace`、`-AstroDemoPart 0…2`（iPhone の画像処理の部分）、`-AstroDemoPanel effects`、
  `-AstroDemoEditor 1`（`DemoLaunch`）

### Android（Qt 6）

Windows・Linux と同じ `apps/qt` を、Qt for Android（6.8）の `qt-cmake` で構成します。画面は同じです
（カメラは INDI とシミュレーター。メーカーの USB の SDK は使いません）。

```bash
# Android（Qt 6.8 の android_arm64_v8a とデスクトップの Qt、Android SDK・NDK 26、JDK 17）
$QT_ANDROID/bin/qt-cmake -S . -B build/android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANDROID_SDK_ROOT=$ANDROID_SDK_ROOT -DANDROID_NDK_ROOT=$ANDROID_NDK_ROOT -DQT_HOST_PATH=$QT_DESKTOP
cmake --build build/android --target apk      # build/android/apps/qt/android-build/…/*.apk（署名なし）
```

* CI（`android` のジョブ）が同じ手順で作ります。APK はテスト用の鍵（ジョブで毎回作る）で署名して
  Artifacts **AstroStudio-android-arm64** に置きます
* スマートフォンでは `ASTRO_MOBILE`：LibRaw はソースから（`ASTRO_LIBRAW_FROM_SOURCE`、FetchContent の
  `ASTRO_LIBRAW_VERSION`）、コアのテストは作らず、GPU は使いません（CPU で計算。`GpuStub`）
* ファイル（`src/FileAccess`、QML では `Files`）：コアはパスで読み書きするので、
  - Android のファイル選択は `content://` の書類を返します。読むときは `FileAccess::readable` がアプリのキャッシュ
    （`imported/<URL・大きさ・日時のハッシュ>/<表示名>`）へコピーし（同じ書類は再利用）、`importImages` はこれを別スレッドで
    進み具合（`Files.busyText`）付きで行います。フォルダー（ツリーの URI）は Qt の `QDir` で一覧します。起動時に、保存した
    設定（`QSettings`）のどこにも出てこない取り込みを消します（`cleanImports`）
  - 保存は `FileAccess::output` のパスに書いてから `finish` で選んだ書類へコピーします（上書きの時は長さも切り詰め）
  - ファイル選択の絞り込み（`nameFilters`）は、スマートフォンでは使いません（FITS・RAW を知らないピッカーで選べなくなるため）。
    読み込みの時に拡張子で外します
  - 画像処理の出力はアプリのフォルダーの `Processing`（`Android/data/<パッケージ>/files/Documents`）に固定
  - タイムラプスのフォルダは写真をすべて `timelapse/` へコピーしてから読みます。ライブスタックの監視フォルダは 1 枚ずつ
    `live/` へコピーし、重ねたら消します（どちらも起動時に空にします。`cleanArea`）
* 動画の書き出しは `VideoWriter` の `MediaCodecWriter`（NDK の AMediaCodec・AMediaMuxer、NV12・BT.709）。
  時間のかかる処理の間は `KeepAwake` が画面を消さないようにします
* 見た目：部品は `apps/qt/style/AstroStyle`（Qt Quick Controls のスタイル。ない部品は Fusion）、色と大きさは `src/Theme`。
  `AdaptivePanes` が、パソコンの左・中央・右の並びと、スマートフォンの画像・設定の上下（横置きは左右）を切り替えます
* 画面：`Main.qml` の `compact`（スマートフォン・タブレットの縦置き）で、メニューバーの代わりに上のツールバーと「…」の
  メニュー（同じ `Action`）、画面は下のタブ（横置きは上）。`ProcessingPage` はタブ（`Loader` で並べ替え）、`AdjustPage` は
  `GridLayout` の行・列を変えて同じ部品を並べ直します。`ImageView` はタッチを自分で扱います（1 本で移動・タップ・ダブルタップ、
  2 本で拡大と移動）
* パソコンでの確認：`ASTRO_FILES_TEST=android` でスマートフォンのつもりで動きます。URL `astrotest:///パス` がほかのアプリの
  書類の代わり（取り込み・書き出しのコピーを通ります）、`ASTRO_FILES_DOCS=フォルダ` がアプリのフォルダーです
  （`ASTRO_FILES_TEST=ios` は保存のダイアログがないピッカーの確かめ）。`ASTRO_EVAL="width = 412; height = 860"` で
  スマートフォンの大きさ（CI で linux-phone-*.png を撮っています）

### GPU

GPU の処理（`Sources/AstroCore/gpu`）は、同じ計算の文（`GpuKernels.inc`）を、macOS では Metal（`GpuMetal.mm`）、
Windows・Linux では OpenCL（`GpuOpenCL.cpp`：NVIDIA・AMD・Intel の GPU）で動かします。文は C の範囲で書き（参照ではなくポインター、
`(int)x` の形の型変換）、3 つ（Metal・OpenCL C・CPU の C++）でそのまま使えるようにしています。OpenCL はグラフィックのドライバーに
付いているライブラリ（`OpenCL.dll`・`libOpenCL.so.1`）を実行時に読み込むので、ビルドにも配布にも追加のものは要りません。
GPU のメモリが別にある OpenCL では、`data()` で CPU に写したバッファーは、次にカーネルが使う前に GPU へ戻します。
アプリは最初に本物の GPU で検査（`selfTest`）をして、合格したときだけ使います。テスト：`ASTRO_TEST_GPU=1` で検査の合格を必須にし、
`ASTRO_OPENCL_CPU=1` で GPU のない環境でも OpenCL の CPU 実装（pocl）で OpenCL のプログラム全体を確かめられます（Linux の CI）。
環境変数：`ASTRO_OPENCL=off`（使わない）、`ASTRO_OPENCL_DEVICE=名前の一部`（GPU を選ぶ）、`ASTRO_OPENCL_MEMORY=MB`（そのメモリしかない GPU のように振る舞う：小さな GPU のテスト。`ASTRO_OPENCL_CPU=1` と一緒に）。

**メモリの少ないパソコンのテスト**：タイムラプスの写真は `tl::FrameMemory`（`as_tl_render`）で、空きメモリが足りる時に始まり、
メモリ不足（`std::bad_alloc`、LibRaw の `LIBRAW_UNSUFFICIENT_MEMORY`）になった写真はほかの写真が終わってから 1 枚だけでやり直します
（以後は同時に 1 枚少なく）。確かめ方は 2 つです。

* 例外がプログラムを終わらせないように：`parallelFor` のスレッドで投げられた例外は、呼んだスレッドで投げ直します（スレッドに残すと
  `std::terminate` で終了）。C API の関数は例外を外に出さず、失敗の値（`nullptr`・0・-1・`AS_RUN_ERROR`、エラー文のある関数は
  「メモリが足りません」など）を返します。コアのテスト「parallel loop」「out of memory in the C API」が確かめます。
  `as_last_out_of_memory()` で処理がメモリ不足で失敗したかが分かります（画像の調整は残した途中の画像を捨てて 1 回やり直します）。
  画像処理が実行のあとメモリに残すフレームは `as_pipeline_frames_memory_kb`・`as_pipeline_release_frames` で外せます
  （Qt：ほかの画面に移って空きが物理メモリの半分未満のとき）
* `ASTRO_FAIL_ALLOC=n`（または `as_test_fail_allocations(n)`）：1 MB 以上の画像の確保を n 回に 1 回失敗させます（1 枚だけでやり直す
  写真は失敗させません）。コアのテスト「time-lapse frames out of memory」がこれで 4 スレッド・12 枚を処理し、全部が同じ結果になることを確かめます。
  アプリでも使えます（Qt：`ASTRO_FAIL_ALLOC=25` で書き出すと、報告に「メモリ不足でやり直し」が出ます）
* Linux の `prlimit --as=バイト数`：プロセスのアドレス空間を制限して、Windows のように確保そのものを失敗させます（Linux は普通、
  メモリを超えて確保でき、足りなくなると強制終了されるため）。`memoryForWork` はこの制限も見ます。例：1200 万画素の Bayer FITS を
  4 スレッドで 4K に（`as_tl_render`、見積もり 1 MB と小さく渡して本当に足りなくする）：2.0 GB で 3 枚がメモリ不足になり、やり直して
  8 枚とも同じ結果

Intel Mac では、CPU とメモリを共有する GPU（内蔵 GPU）があればそちらを使います（バッファが共有メモリなので、
外付けの GPU〔AMD〕ではアクセスのたびにバスを通るため）。外付けの GPU だけの Mac（Mac Pro など）ではそれを使います。

## ドキュメント

ドキュメントは日本語（`README.md`・`docs/*.md`）で書き、英語に訳しています（`README.en.md`・`docs/en/*.md`）。
ドキュメントを直すときは両方を直します。

## 今後の課題

* 月・惑星：実際の惑星の動画（SER・AVI）での調整（合わせる点の大きさ・評価の初期値）、自動の切り抜き（惑星）、ProRes・HEVC の動画の書き出し（回転する木星の動画など）
* 月・惑星：スタック後のエッジの強さなどを RegiStax・PIPP を参考に調整
* ライブスタック・極軸合わせ：実際のカメラ（ZWO・INDI）・実際の空での確認と調整、デジカメの直接の接続（ImageCaptureCore）

### 署名して配布する（Apple Developer Program）

* **Mac（Developer ID＋公証）**：GitHub の Settings → Secrets and variables → Actions に次の 5 つを入れると、リリースの Mac 版は
  署名と公証つきになります（ないときは署名なし）。`MAC_CERT_P12_BASE64`（「Developer ID Application」の証明書と秘密鍵を
  キーチェーンアクセスから書き出した .p12 を `base64 -i cert.p12 | pbcopy`）、`MAC_CERT_PASSWORD`（書き出しのパスワード）、
  `NOTARY_KEY_P8_BASE64`・`NOTARY_KEY_ID`・`NOTARY_ISSUER`（App Store Connect の API のチームキー）。
  手元で作るときは `tools/build_mac_app.sh` の先頭の説明の通り
* **iPhone・iPad（TestFlight）**：`Config/AstroStudio.local.xcconfig` に `ASTRO_IOS_TEAM` と自分の `ASTRO_IOS_BUNDLE_ID` を書き、
  App Store Connect で同じ Bundle ID のアプリを作ってから、Xcode の Product → Archive → Distribute App → TestFlight。
  API の利用の申告は `Resources/PrivacyInfo.xcprivacy` です
