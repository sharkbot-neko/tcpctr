# tcpctr

libctru 製の **3DS sysmodule（バックグラウンドシステムモジュール）** として動作する TCP デバッグサーバです。
TCP 経由で対象プロセスのメモリ読み書きと **Action Replay (AR) コードの送信・実行** ができます。
コマンドはテーブル駆動のディスパッチャで実装しているため、新しい命令を追加するのが簡単です。

## 機能

- `soc:U` による TCP サーバ（起動時は Wi-Fi が有効になるまで自動リトライ）
- `svcGetProcessList` / `svcDebugActiveProcess` / `svcReadProcessMemory` / `svcWriteProcessMemory` によるプロセス列挙・アタッチ・メモリアクセス
  - `EnableForceDebug` により、デバッグ許可フラグのないゲームにもアタッチできます（Luma3DS のカーネルデバッグ機能が必要）
  - `0x08xxxxxx` などのヒープ領域を含む全アドレス範囲を直接アクセス可能
- CTRPF v0.5.0 互換の AR コードインタプリタ（条件分岐・ループ・レジスタ・演算・パッチ・検索など）
- 行ベースのテキストプロトコル＋ドット終端で、実装がシンプルで拡張しやすい構成

## 必要環境

- devkitARM / libctru（`DEVKITPRO`, `DEVKITARM` 環境変数を設定）
- [Project_CTR / makerom](https://github.com/3DSGuy/Project_CTR)（`make cxi` 用）
- Luma3DS 導入済みの 3DS
  - Luma 設定で **"Enable loading external FIRMs and modules"** を有効化（`/luma/sysmodules/` の CXI を使う場合）
  - **"Enable debugger"**（カーネルデバッグ）を有効化
  - Wi-Fi に接続されていること

> **重要（起動方法）**: `000401300000DA02` は独自 TitleID のため、Luma3DS の起動時に PM が自動で起動しません。
> CIA をインストールしたうえで、同梱の **3dsx ランチャー（`tcpctr_launcher.3dsx`）から毎回起動**してください。
> （自動起動させたい場合は、既存の組み込み sysmodule の TitleID に置き換える別構成が必要です。）

## ビルド

```sh
make            # tcpctr.elf を生成
make cxi        # 000401300000DA02.cxi（Luma 外部 sysmodule 用）
make cia        # 000401300000DA02.cia（FBI インストール用）
make launcher   # tools/launcher/tcpctr_launcher.3dsx（起動用 3dsx）
make release    # 上記すべてを生成
make clean
```

`sysmodule.rsf` の `UniqueId` は `0x0000DA`（TitleID `000401300000DA02`）です。
他の外部 sysmodule（例: sys-ftpd の `000401300000D902`）と衝突しない範囲で変更できます。
変更した場合は `tools/launcher/source/main.c` の `TCPCTR_TID` も合わせてください。

## インストールと起動

1. `000401300000DA02.cia` を FBI で **sysNAND または EmuNAND** にインストール
   - 代わりに / 併用して `000401300000DA02.cxi` を `/luma/sysmodules/000401300000DA02.cxi` にコピーしても構いません
     （Luma 設定 "Enable loading external FIRMs and modules" ON 時は、CXI の内容が CIA より優先されます）
2. HBMenu から `tools/launcher/tcpctr_launcher.3dsx` を起動して sysmodule を起動
   - `pm:app` の `LaunchTitle` を呼び出すだけなので、既に起動中なら何もしません（再起動後は再度ランチャーを実行）
   - ランチャーの結果は画面と `sdmc:/tcpctr_launcher.log` に表示されます
3. Wi-Fi 接続後、3DS の IP アドレスに対して TCP ポート `50000` で接続

起動ログ / エラーログは `sdmc:/tcpctr.log` に追記されます（`TCPCTR_LOG_PATH` で変更可能）。
ログが作られない場合は sdmc: のマウント状態を、`socInit` のリトライが続く場合は Wi-Fi 接続を確認してください。

## プロトコル

1 行 = 1 コマンド（大文字小文字を区別しません）。数値はすべて 16 进制です。
応答は以下の形式で、最後の `.` 行で終端します。

```text
OK
<本文...>
.
```

エラー時は先頭行が `ERR <コード>` になります。

| コード | 意味 |
| --- | --- |
| 1 | 引数不足 / 不正 |
| 2 | 構文・AR コードのパースエラー |
| 3 | svc* の失敗 |
| 4 | 対象メモリの読み書き失敗 |
| 5 | 非対応の操作 |
| 6 | 上限超過 |
| 7 | ソケット I/O エラー |
| 8 | 対象プロセス未アタッチ |

## コマンド

| コマンド | 説明 |
| --- | --- |
| `HELP [name]` | コマンド一覧 / 個別のヘルプ |
| `PING` | 生存確認（`PONG`） |
| `VERSION` | バージョン表示 |
| `PROCS` | 動作中プロセス一覧（PID / プロセス名 / TitleID） |
| `ATTACH <pid\|name>` | デバッガをアタッチ（PID またはプロセス名の先頭最大 8 文字） |
| `DETACH` | アタッチ解除（切断時にも自動実行） |
| `STATUS` | アタッチ中プロセスの表示 |
| `RD32 <addr> [count]` | 32bit 読み取り（count は 1〜128） |
| `RD16 <addr> [count]` | 16bit 読み取り |
| `RD8 <addr> [count]` | 8bit 読み取り |
| `WR32 <addr> <value>` | 32bit 書き込み |
| `WR16 <addr> <value>` | 16bit 書き込み |
| `WR8 <addr> <value>` | 8bit 書き込み |
| `AR <words...>` | 8 桁 16 進の AR コードワードをそのまま実行 |
| `ARLINES` | `.` 行までの複数行の AR コード（`XXXXXXXX YYYYYYYY` 形式）を実行 |
| `ARSTATE [RESET]` | AR レジスタの表示 / リセット（storage レジスタは実行間で保持） |

### 使用例

```text
PROCS
ATTACH 0x00123456
RD32 0x08000000 4
WR32 0x08000000 12345678
AR 08000000 0000002A
ARLINES
08000000 0000002A
10000004 000000FF
.
```

`ARLINES` は `E` / `FE` / `F0F00000` コードの追加データワードも 1 行に 1 ワードずつ並べて入力できます。

### ホスト側クライアント

Python 3 のみで動作する簡易クライアントを同梱しています。

```sh
python tools/tcpctr_client.py 192.168.1.10
python tools/tcpctr_client.py 192.168.1.10 -c "PROCS"
python tools/tcpctr_client.py 192.168.1.10 -c "ATTACH 0x00123456"
python tools/tcpctr_client.py 192.168.1.10 -f cheats.txt   # AR コードファイルを ARLINES で送信
```

## 新しいコマンドの追加方法

`source/commands.c` の `g_commands[]` にエントリを 1 行追加し、ハンドラを実装するだけです。

```c
static int cmdMyCommand(server_ctx_t *ctx, const char *args, resp_t *resp)
{
    (void)ctx;
    args = skipSpaces(args);
    respPrintf(resp, "ARGS: %s\n", args);      /* 本文は respPrintf で追加 */
    /* 失敗時は respSetError(resp, PROTO_ERR_ARGS, "..."); を返す */
    return PROTO_OK;
}

static const command_t g_commands[] = {
    /* ... */
    { "MYCMD", "<arg>", "My new command", cmdMyCommand },
};
```

- `server_ctx_t`（`source/commands.h`）経由でアタッチ済みハンドル `ctx->debug` や AR レジスタ `ctx->ar` にアクセスできます
- `respPrintf` / `respSetError` の実装は `source/protocol.h`、エラーコードは `PROTO_ERR_*` を参照
- 応答の終端 `.` は `cmdDispatch()` の呼び出し元が自動で付けるため、ハンドラ側では不要です

## AR コードの実装メモ

`ctrpluginframework/Assets/ARCodesTypes.txt` および CTRPF v0.5.0 の `ARHandler.cpp` を参考にしています。

- 対応: `0` / `1` / `2` 書き込み、`3`〜`A` 条件分岐（32/16bit、マスク付き）、`B0`、`C0`〜`C2` ループ、`D0`〜`DB`、条件モード・レジスタ操作・float モードを含む `DF`、`E0` パッチ、`F0` 浮動小数点切替、`F1`〜`FB` 演算／コピー、`FE` パターン検索、`FF` 乱数
- 非対応（明確な `ERR 5` を返します）:
  - `F0F00000` 独自 ARM アセンブリ実行（対象プロセス内でコードを実行する仕組みが必要）
  - `FD` フックコード（CTRPF 固有のフック機構）
  - `DD` / `DE` キーパッド／タッチ条件（sysmodule から HID 入力を参照しない設計のため）

### ファイル構成

| パス | 役割 |
| --- | --- |
| `include/config.h` | ポート・上限値・ログパスなどの定数 |
| `source/main.c` | `__appInit` / `__appExit`、TCP サーバループ |
| `source/protocol.h` | 応答バッファ・行読み取り・`.` 終端出力 |
| `source/commands.h` / `.c` | コマンドテーブルとディスパッチャ、各コマンド実装 |
| `source/ar.h` / `.c` | AR コードのパーサとインタプリタ |
| `source/process_mem.h` / `.c` | プロセス列挙・デバッグアタッチ・メモリ読み書き |
| `sysmodule.rsf` | makerom 用 RSF（Base / EnableForceDebug / SVC・サービス権限） |
| `tools/tcpctr_client.py` | ホスト側 TCP クライアント |
| `tools/launcher/` | sysmodule を `pm:app` で起動する 3dsx ランチャー |

## ライセンス

LICENSE を参照してください。
