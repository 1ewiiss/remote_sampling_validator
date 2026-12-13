# Seed 47 进程协议 v1

在仓库根目录用本机 Python 运行。第 1 天的 `smoke_test` 使用固定的合成点位。

```powershell
python python/seed47/worker.py --request tests/fixtures/seed47/request.json
```

- **请求**采用 UTF-8 JSON。`protocol_version` 为整数 `1`。`job_id` 是任务 ID，重试时沿用。`run_id` 标识单次运行，重试时与 `output_dir` 一起换新。`output_dir` 是本次运行专用、尚未创建的目录。样例使用相对于进程工作目录的路径，Qt 可直接传绝对路径。
- **进度**每行是一条 UTF-8 JSON，写入标准输出并立即刷新。接收端按换行分帧，保留尚未收齐的行。`stage` 为阶段，`status` 为 `running`、`succeeded` 或 `failed`，`percent` 是 0–100 的整数。每条事件回传版本、任务 ID 和运行 ID。标准错误提供 UTF-8 诊断。
- **结果**在运行目录写入 `result.json`，回传版本、任务 ID 和运行 ID。`points` 按抽样顺序排列。`row`、`col` 从 0 开始，`product_code` 保留产品原编码，`risk` 在 `[0, 1]`。`layer` 是从 0 开始的原抽样层号，用它关联 `layers` 中的 `N_h`（层内有效像元数）和 `n_h`（该层实际样点数）。

首次运行应返回 `0`，标准输出逐行解析后与 `progress.jsonl` 一致，结果与 `result.json` 样例的 JSON 内容一致。原样再次运行会因输出目录已存在而返回 `1`，输出 `progress-failed.jsonl` 所示进度并保留上次结果。请求不可读或无效时返回 `2`，诊断写入标准错误。只有进程成功退出且结果校验通过时，调用方才采用本次结果。
