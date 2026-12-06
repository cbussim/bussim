# fw-engine — 汎用シミュレータ実行エンジン（最小形）

`simulator-architecture.md` の実行エンジンを、ハードウェア非依存の
C（C99）で実装したもの。バス側の実処理は `backend_t` の関数テーブル
越しであり、GPIO・FSP・FreeRTOSに依存しない。

| ファイル | 内容 |
|---|---|
| engine.h / engine.c | イベント実行、調停、同期安全、実行予算、バッファ整合、実行記録 |
| backend_host.h / .c | ホスト検証用バックエンド（模擬時計＋模擬相手側） |
| test_engine.c | ホスト検証スイート |

ビルドと実行：

```
gcc -std=c99 -Wall -Wextra -Werror -I. engine.c backend_host.c test_engine.c -o test_engine
./test_engine
```

検証範囲（2026-11-13、全73項目合格。結果ログ＝
test-results-2026-11-13.txt、ソースのハッシュ付き）：

- 時刻順序（複数シーケンス）、WAIT_SERVED、IRQ_SET
- BRANCH／LOOP（提示3回・累積供給15語）
- 調停優先度（§3.2）：調停優先度だけを入れ替えると提示順が入れ替わる
- WAIT_SYNC：成功／タイムアウト／参加者消失／循環待ち検出（§4.4）
- 実行予算：時間の進まないループ、実行回数上限（§4.5）
- 論理時刻：8ビットカウンタで 2^40 超の時刻まで正確（§2.4）
- バッファ整合：範囲検証、世代不一致（開始前チェック＋実行時
  DATA_STALE）、提示中ロックへの書込拒否、欠乏→到着で再開（§3.4）

RA8Dへの移植で必要なもの：

- バックエンド実装：now64（GPT32＋エポック拡張）、present
  （rt-engine-design の従動供給：先行提示＋RD割込み）、served_total
  （RD割込みの累積カウント）、irq_set（GPIO）。
- メモリは静的確保版 `engine_create_static()` を使う（実装・検証
  済み）。エンジン本体は約330 KBで、大半は実行記録8192件分。
  RA8Dの内部SRAM（1 MB）に置けるが、記録容量がサイズの lever になる。
- アーミング（P-67）と期限超過の記録（P-66、RES_LATE）は実装・
  検証済み。engine_set_timing(late_tol, arm_lead) で設定する。
  バックエンドが present_arm を持たない場合は従来動作になる。
- 実行タスクから engine_step を周期またはイベント駆動で呼ぶ。
  engine_step 自体はブロッキングしない。ただし**時刻精度の要る信号
  操作は step の起床に依存させない**：IRQ0はGPTハードウェア、
  RD従動とHC応答は割込み、FLAG/IRQ2はバックエンドの状態機械が
  出す。step は「データの用意と予定の管理」を担い、信号の実変化は
  バックエンド側で起きる（sample-reuse-survey.md の設計回答を参照）。

最小形の割り切り（仕様の今後の拡張点）：

- LOOP はシーケンスあたり同時に1つ（入れ子は未対応）。
- PRESENT のプリエンプションはしない（調停は提示開始順のみ）。
- BRANCH の分岐先（target）と条件閾値（cond_val）は分離済み。
- バリア破綻時のラン方針（全体停止／部分継続）は、現実装では
  「関係シーケンスを異常終了、他は継続」で固定。
