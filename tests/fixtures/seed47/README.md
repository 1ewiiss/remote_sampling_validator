# Seed 47 进程协议 v1

适用于 RSV v1.0.1。软件版本和进程协议版本独立，`protocol_version` 仍为 `1`。使用 Python 3.10.19 和锁定依赖运行以下样例。发布时的 38 项单元测试覆盖本地数据和模拟 GEE 场景，不需要真实 GEE 配额。

`smoke_test` 使用固定合成点位，用来检查 worker 的退出码、进度和结果协议。从仓库根目录运行以下命令即可。

```powershell
python -B python/seed47/worker.py --request tests/fixtures/seed47/request.json
```

- **请求**采用 UTF-8 JSON。`protocol_version` 为整数 `1`。`job_id` 是任务 ID，重试时沿用。`run_id` 标识单次运行，重试时与 `output_dir` 一起换新。`output_dir` 是本次运行专用、尚未创建的目录。样例使用相对于进程工作目录的路径，Qt 可直接传绝对路径。
- **进度**每行是一条 UTF-8 JSON，写入标准输出并立即刷新。接收端按换行分帧，保留尚未收齐的行。`stage` 为阶段，`status` 为 `running`、`succeeded` 或 `failed`，`percent` 是 0–100 的整数。每条事件回传版本、任务 ID 和运行 ID。标准错误提供 UTF-8 诊断。
- **结果**在运行目录写入 `result.json`，回传版本、任务 ID 和运行 ID。`points` 按抽样顺序排列。`row`、`col` 从 0 开始，`product_code` 保留产品原编码，`risk` 在 `[0, 1]`。`layer` 是从 0 开始的原抽样层号，用它关联 `layers` 中的 `N_h`（层内有效像元数）和 `n_h`（该层实际样点数）。

当 `out/seed47/run-001` 尚不存在时，首次运行应返回 `0`，标准输出逐行解析后与 [progress.jsonl](progress.jsonl) 一致，结果与 [result.json](result.json) 样例的 JSON 内容一致。原样再次运行会因输出目录已存在而返回 `1`，输出 [progress-failed.jsonl](progress-failed.jsonl) 所示进度并保留上次结果。请求不可读或无效时返回 `2`，诊断写入标准错误。只有进程成功退出且结果校验通过时，调用方才采用本次结果。

## 网格、光谱与协议单测

在具备 [锁定依赖](../../../python/seed47/requirements-lock.txt) 的 Python 环境中，从仓库根目录执行。

```powershell
python -B -m unittest discover -s tests/fixtures/seed47 -p "test_*.py" -v
```

测试会在临时目录生成小型 GeoTIFF，覆盖有效像元掩膜、NoData（含 64 位整数）、合法编码 0、坐标与重投影，并检查中文解译工作簿、GEE 授权入口、精度报告和 worker 写入失败进度。真实模型、GEE 授权和桌面验收见 [土地覆盖精度评估桌面指南](../../../src/docs/seed47_desktop_guide.md)。
