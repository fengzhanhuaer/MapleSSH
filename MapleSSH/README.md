# MapleSSH

Windows x64 原生 SSH 客户端初版，界面使用 wxWidgets，终端使用 libvterm，SSH 使用 libssh2 / OpenSSL。现有仓库中的 MapleStore 不作改动。

## 使用

1. 把 dist/MapleSSH.exe 放到有写权限的普通目录，直接运行，无需安装。
2. 启动直接进入主界面，无需创建账号或设置主密码。程序会在 EXE 同目录创建 config/。
3. 通过工具栏“凭据”或“会话 → 凭据管理”建立命名凭据，填写用户名及密码或私钥；一份凭据可用于多台主机。导入的私钥以内容保存，不依赖原文件路径。编辑共享凭据后，相关主机下次连接或重连使用更新值；正在使用的凭据不能直接删除。
4. 新增或编辑会话时填写名称、主机、端口；分组可下拉选择已有名称，也可输入新名称，留空表示未分组。再从下拉框选择已有凭据，也可点“管理凭据…”创建或修改。取消会话编辑会同时放弃该窗口中的凭据修改。右键分组名称可重命名，同组会话一并更新。
5. 双击会话连接；首次连接先核实服务器指纹，再选择是否信任。指纹变化会阻止认证，不自动覆盖记录。
6. 多标签终端支持 UTF-8、ANSI 颜色、备用屏幕、窗口尺寸同步、滚动和选择复制。Ctrl+Shift+C/V 复制粘贴，Ctrl+滚轮调整字号，多行粘贴需要确认。
7. 在“备份 → WebDAV 设置”填写 MapleStore 的 HTTPS 地址（含 /dav/）、账号、密码、备份目录名及云端最多保留备份份数（1–100，默认 10 份），点击“测试登录”检查当前填写的设置。成功后点击 OK 保存，再手动备份或管理/恢复。每次手动备份上传并通过回读校验后，超出保留上限的最旧备份会自动删除；也可在“管理备份 / 恢复…”窗口中手动删除单个旧备份或一键清理超额旧备份。程序不会自动同步或自动上传。

## MCP 工具服务

从“视图 → MCP 服务”开启后，MapleSSH 默认在本机 127.0.0.1 的 18542 端口提供 MCP Streamable HTTP 端点：

    http://127.0.0.1:18542/mcp

可在“视图 → MCP 服务设置…”中自定义监听 IP（如 `127.0.0.1`、`0.0.0.0`、`::1` 或本机网卡 IP）与端口（`1–65535`），并一键复制端点地址；若服务正在运行，保存修改后会按新地址自动重启监听。MCP 服务端支持多线程并发连接、HTTP/1.1 Keep-Alive 复用、`Transfer-Encoding: chunked` 分块传输、协议版本协商及 `DELETE /mcp`，并在 `config/mcp.log` 记录脱敏运行日志（仅含时间、方法、状态码、耗时与断开原因，自动限容轮转，不记录密码/私钥或终端正文）。MCP 地址配置与日志仅保存在本机，不会上传到云端备份。

当前提供 list_sessions、get_session_status、connect_session、send_terminal_input、read_terminal_output 和 disconnect_session。connect_session 只接收已保存会话的 ID，使用本机凭据开始连接；首次连接可能需要在 MapleSSH 界面确认主机指纹。密码、私钥和主机指纹不会通过接口返回。关闭菜单项后立即停止监听。默认仅绑定回环地址；如改为非回环 IP（例如 `0.0.0.0` 或局域网 IP），请注意当前接口没有访问令牌，仅在受信任网络环境使用。

另提供 5 个异步文件工具（共 11 个工具）：

| 工具 | 参数 | 返回 |
| --- | --- | --- |
| list_directory | session_id、path（默认 .） | job_id，使用 get_file_job 获取目录条目 |
| upload_file | session_id、local_path、remote_path、overwrite（默认 false） | job_id，先等待界面批准本机文件访问 |
| download_file | session_id、local_path、remote_path、overwrite（默认 false） | job_id，先等待界面批准本机文件写入 |
| get_file_job | job_id | 状态、进度、错误或目录结果 |
| cancel_file_job | job_id | 取消后的实际状态；已完成任务不能撤销 |

文件工具只用于当前已连接且已完成主机验证的会话。上传下载的本机路径和远程路径须为绝对路径；AI 不读取本机配置文件获取凭据。上传下载会弹出非模态批准窗口，用户核对主机、两端路径和是否覆盖后才能开始；拒绝、关闭批准窗口或关闭 MCP 时不启动待批准传输。状态包括 awaiting_approval、running、succeeded、failed、cancelled；started、job_id 或输入已接受都不表示操作完成，须查询实际结果。关闭 MCP 会取消由 MCP 提交且未完成的文件任务，不影响手工启动的传输。主窗口关闭或切换连接后，旧批准不能用于新连接。

每个连接最多保留最近 32 个后台文件任务，MCP 保留最多 64 个任务索引，过期后查询会明确报错。端点目前没有访问令牌：开启后本机进程可以调用已有的终端工具，文件上传下载额外逐次批准；不要将此端口代理到局域网或公网。

“测试登录”在后台只读检查 WebDAV 根目录，显示登录成功或账号密码、权限、地址、证书/连接等错误；备份子目录尚未创建也可测试。测试不保存设置、不创建目录或上传文件，写入权限由实际备份验证。填写网页登录首页会提示检查 WebDAV 地址；测试中可取消，修改设置后需重新测试。

手动恢复列表按最新备份在前排列，将标准备份文件名中的 UTC 时间转换为本机时间，显示为 YYYY-MM-DD HH:MM:SS，并隐藏随机标识。同一显示时间的多份备份加序号区分；无法识别时间的文件保留原名，选中后仍按对应原文件恢复。

## 底部一体化工作区（文件管理 / 系统监控 / Docker / 快捷命令）

每个 SSH 会话标签采用上下分栏设计：上方为深蓝灰交互终端与紧凑命令输入栏，下方为多子标签工作区（可通过工具栏“工作区”、“视图 → 底部工作区”或 Ctrl+Shift+F 收起与展开）。

### 1. 双栏 SFTP 文件管理

- 左侧为远程目录树（自动记录已展开路径，点击节点快速跳转），右侧为详细文件列表（显示文件名、人类可读大小、文件类型、修改时间、POSIX 权限与所有者/组，支持点击列头排序与浏览历史下拉菜单）。
- 连接并显示面板后自动加载远程登录目录，可在路径栏回车跳转、双击目录进入、点击“上级”或“刷新”。非根目录列表顶部保留 `..`。浏览只改变 SFTP 路径，不自动向终端发命令；目录列表最多显示 4000 项。
- 支持单文件与递归目录传输：“上传文件…” / “上传目录…”上传至当前远程目录；选中文件或目录后点击“下载…”（或右键“下载所选目录…”/“下载所选文件…”）保存到本机。后台传输显示累计字节进度并支持取消，跳过符号链接，同一会话一次只运行一个文件任务，界面操作和 MCP 共用这一限制。
- 右键支持“上传到当前目录…”、“下载所选文件…”、“复制远程完整路径”及“在终端 cd 到所选/当前目录”（使用 POSIX shell 安全引用）。
- 采用内置 libssh2 SFTP，不调用外部 `scp.exe`，认证前严格核对服务器公钥与当前已验证终端完全一致。上传下载均采用同目录临时文件 + 原子重命名提交，默认拒绝静默覆盖。

### 2. 远程服务器与 Docker 实时监控

- **系统监控子标签**：使用独立的后台只读 SSH 通道（同样严格校验当前终端已固定的主机公钥，不占用或污染前台交互终端），实时绘制 CPU 使用率与历史曲线、物理内存（RAM）与交换空间（Swap）、主网卡上下行流量曲线、文件系统与磁盘挂载容量条，以及按 CPU 排序的活跃进程列表。支持复制主机 IP、切换采样频率（2s / 3s / 5s / 10s）、暂停/继续与手动刷新。
- **Docker 容器子标签**：切换到此子标签时按需采集远程 `docker ps -a` 与 `docker stats --no-stream` 数据，展示容器运行状态、CPU%、内存占用/限制、网络 I/O、镜像与端口映射；右键容器可快速向终端发送实时日志跟踪（`docker logs -f`）、进入容器 Shell（`docker exec -it`）或经确认后启动/停止/重启容器。

### 3. 命令输入栏与快捷命令

- 终端正下方配备紧凑深色命令框：支持多行粘贴，`Enter` 或 `Ctrl+Enter` 直接发送，`Shift+Enter` 换行，`Alt+↑` / `Alt+↓` 或右侧“历史”按钮回溯本会话已发送命令，“快捷 ▾”可一键发送或保存快捷命令。
- 底部“快捷命令”子标签展示所有会话共享的命名快捷按钮（最多 200 条，随 WebDAV 手动备份与恢复），点击即发，右键编辑或删除。

## 串口连接与调试（Serial / COM）

- 通过工具栏 **“串口”**、菜单 **“会话 → 新增串口会话 (COM)… (Ctrl+Shift+S)”** 或在会话对话框中切换连接类型为 **“串口调试 (Serial / COM)”** 创建串口会话，无需配置 SSH 凭据，且可随本机配置与 WebDAV 手动备份一并保存。
- 自动通过 Windows SetupAPI 枚举本机可用串口及芯片友好名（如 `COM20 USB-SERIAL CH340`，原生支持 `COM10+`），支持自定义波特率（`110–4000000`，含 `115200`、`921600`、`1500000`、`2000000`）、数据位（5–8）、校验位（N/O/E/M/S）、停止位（1/1.5/2）及流控（无 / `RTS/CTS` / `DTR/DSR` / `XON/XOFF`）。
- 串口终端保留完整 ANSI 颜色与划词复制粘贴，同时在底部提供串口调试工具栏：实时 RX/TX 字节统计与清零、**HEX 显示 / HEX 发送**、**行级毫秒时间戳**、**本地回显**、**DTR / RTS 电平切换**、**Break 中断信号**、**行尾结束符选择（`\r\n` / `\n` / `\r` / 无）**、**定时循环发送**、**清屏**与**一键保存日志**。
- 支持**串口自动登录**：可在串口会话设置中勾选 **“启用自动登录”** 并配置登录用户名与密码（免密板卡密码可留空），并在底部调试栏随时开关。连接后静默唤醒并自动识别 `login:` / `Password:` 提示（忽略 `Last login:` 与 `sudo` 提示），支持板卡重启后自动重新登录，连续认证失败两次后自动暂停以避免死循环。

## GitHub 在线检查更新与原位升级

- 点击工具栏 **“检查更新”**、菜单 **“帮助 → 检查 GitHub 更新…”** 或按 `Ctrl+Shift+U` 打开升级窗口。程序默认不自动后台联网检查，仅在手动打开升级窗口时请求 GitHub Releases。
- 升级流程只信任 GitHub 官方 HTTPS 域名，自动筛选仓库中最新的 `maplessh-v*` 稳定版 Release，先读取 `MapleSSH.exe.sha256`，再流式下载 `MapleSSH.exe`，在落盘前增量校验 **SHA-256 摘要** 与 **Windows x64 PE 可执行文件头**。
- 校验通过后，将当前运行中的 `MapleSSH.exe` 原子重命名为 `.old`，以新程序原位替换，并在退出释放 `config/.lock` 后自动拉起新版本进程；下次启动自动清理残留 `.old` 备份文件，本机 `config/` 配置与主机信任记录完整保留。

## 文件与备份边界

- config/vault.json：版本 3 明文 JSON，独立保存会话、凭据目录、快捷命令和本机 WebDAV 设置。会话通过 credential_id 引用凭据；SSH 密码、私钥内容、私钥口令及 WebDAV 密码均保存在配置中，没有额外主密码或密钥文件。
- config/known_hosts：本机主机信任记录，不含凭据，不上传。config/.lock 用于阻止同时写同一配置。
- 云端 maplessh-*.msb：内容为版本化明文 JSON，备份会话、完整凭据目录（包括尚未分配的凭据）、引用关系及快捷命令，不含指纹、WebDAV 地址/账号/密码、命令框草稿、日志或终端输出。临时文件经 MOVE / Overwrite: F 发布，再回读校验，避免覆盖已有备份。WebDAV 账号需有创建、写入、移动及删除临时文件的权限。
- 网络中断或取消可能留下 maplessh-upload-*.tmp 明文临时文件，不会出现在备份列表中，可在 WebDAV 文件管理中手动清理。
- 恢复无需主密码；先完整解析和校验，并在确认窗口展示**备份与当前本地数据的差异对比简介**（按会话、凭据、快捷命令分别列出新增、覆盖修改与将被移除的本地条目，且不暴露任何明文密码/私钥，默认焦点在“取消”以防误操作），确认后再替换会话列表、凭据目录和快捷命令。保留当前 WebDAV 设置、MCP 监听地址、主机信任和已打开连接，并先保留 config/vault.before-restore.*.json 本机恢复副本。版本 1、2 备份没有快捷命令，确认恢复后快捷命令列表为空。
- 版本 1、2 明文配置与备份可自动读取，快捷命令初始为空。版本 1 还会将原会话内的相同认证资料合并为可复用凭据；不同认证资料保留独立记录。首次保存旧配置前，分别保留 config/vault.before-credentials.*.json（版本 1）或 config/vault.before-quick-commands.*.json（版本 2）原文件副本，再写入版本 3。旧程序不能读取版本 3，回退时需使用原文件副本。
- HTTPS 保护传输，配置、备份和恢复副本本身不加密；有这些文件读取权限的人可以读取其中凭据。EXE 可以单独分发；迁移已有本机数据需另带 config/，或在新机器填写 WebDAV 设置后手动恢复备份。
- 旧版加密 vault.msv 会被识别并保留，不自动重置或覆盖；须先用旧版读取并迁移。旧版加密备份也需先用旧版解密，新版不会尝试无密码解密。
- 远程 WebDAV 只允许 HTTPS，证书正常校验；仅回环地址允许 HTTP。本程序不提供跳过证书或跳过 SSH 主机身份检查选项。

## 构建

构建机器需要 Windows x64、Visual Studio C++ 桌面工作负载及 Windows SDK、CMake 3.24+、原生 Windows Perl（如 Strawberry Perl）。Perl、CMake、Go 都不是最终程序的运行依赖。

在仓库根目录的 PowerShell 中执行：

    ./MapleSSH/scripts/build.ps1 -PerlPath 'C:/Strawberry/perl/bin/perl.exe'

脚本按固定版本下载并校验源码 SHA-256，静态构建 wxWidgets 3.2.11、libssh2 1.11.1、OpenSSL 3.5.9、libvterm 0.3.3，使用 nlohmann-json 3.12.0。统一使用 MSVC /MT。也可用 -WxSource 指定完整的同版本 wxWidgets 源码，避免重复下载。网络下载中断可再次执行以续传，散列不匹配则停止。

构建结束运行 CTest 和 PE 导入检查，输出 dist/MapleSSH.exe 与 SHA-256 文件；只需分发 EXE。帮助菜单可查看内嵌第三方许可证。

### GitHub 自动编译与发布

仓库中的 `.github/workflows/maplessh.yml` 使用 GitHub 托管的 Windows 2022 x64 环境，直接调用 `scripts/build.ps1`，自动准备并校验依赖、注入本次发布版本号、静态编译、运行 CTest、检查 PE 导入，并运行隔离的 SSH/SFTP/WebDAV 集成测试。

- **推送 `main` 自动发布**：修改 `MapleSSH/**` 或 `.github/workflows/maplessh.yml` 并推送到 `main` 时，工作流自动读取 `MapleSSH/CMakeLists.txt` 中的 `MAPLE_VERSION` 并对比仓库已有 `maplessh-v*` 标签自动递增补丁版本号，将版本号编译进 `MapleSSH.exe` 后自动创建 `maplessh-vX.Y.Z` 标签与 GitHub Release，上传 `MapleSSH.exe` 和 `MapleSSH.exe.sha256`。
- **Pull Request 验证**：仅执行完整构建、测试与产物上传（Artifacts 保留 14 天），不创建 Release。
- **手动运行（Run workflow）**：可在 Actions 页面点击 **Run workflow**，支持填写自定义版本号（留空则自动递增）及选择是否发布 Release。
- **手动推送标签发布**：也可手动推送 `maplessh-v主版本.次版本.修订版本` 标签（如 `maplessh-v1.0.0`），构建通过后按该标签版本发布。

手动标签发布示例：

```powershell
git tag -a maplessh-v1.0.0 -m "MapleSSH 1.0.0"
git push origin maplessh-v1.0.0
```

下载后可用 `(Get-FileHash ./MapleSSH.exe -Algorithm SHA256).Hash` 与校验文件中的 SHA-256 比较，也可直接在客户端内点击 **“检查更新”** 自动完成校验升级。MapleSSH 与 MapleStore 分别使用 `maplessh-v*` 和 `maplestore-v*` 标签区分各自发布。

### VS Code 直接构建

用 VS Code 打开仓库根目录，安装 CMake Tools 扩展。本仓库已设置相对源码目录和 CMake Presets，无需再手动选择工具包。预设使用 Visual Studio 2026 x64 和 CMake 4.2+，复用 out/build，不影响已运行的 dist/ 程序。

首次在新机器构建仍需先运行上面的 build.ps1，准备并校验依赖及静态 OpenSSL；预设不会自动下载安装依赖。默认 wxWidgets 路径与 prepare-deps.ps1 一致，已有构建缓存或自定义 MAPLE_WX_SOURCE 会保留。

1. 执行命令面板中的 CMake: Select Configure Preset，选择 windows-x64。
2. 执行 CMake: Select Build Preset，选择 release，然后点击 CMake 面板的“生成”。测试预设同样选择 release。
3. 输出为 out/build/bin/Release/MapleSSH.exe；IDE 构建不自动复制到 dist/，以免覆盖正在使用的程序。

如果面板仍显示“未选择工具包”，执行 Developer: Reload Window 后重新选择预设。也可在仓库根目录终端执行：

    cmake --preset windows-x64 -S MapleSSH
    cmake --build MapleSSH/out/build --config Release --parallel 8
    ctest --test-dir MapleSSH/out/build -C Release --output-on-failure

## 验证

    ctest --test-dir MapleSSH/out/build -C Release --output-on-failure
    ./MapleSSH/scripts/integration.ps1
    ./MapleSSH/scripts/integration.ps1 -MapleStore

联调脚本额外需要 Go 1.26，启动仅监听回环地址的临时 SSH/WebDAV 服务，使用临时随机凭据；-MapleStore 则另行编译仓库中的 MapleStore，并用隔离的数据和配置目录验证实际服务兼容性。结束后停止自己启动的进程并清理隔离目录。不会连接部署中的 MapleStore、真实 SSH 主机或使用生产凭据。

    ./MapleSSH/out/build/bin/Release/MapleSSH.exe --smoke-test

冒烟模式使用临时配置目录，打开空主窗口并在 15 秒后自动退出，不读取真实配置。它不代替真实中文输入法、vim/top、多屏 DPI、断网恢复、文件浏览器交互和干净 Windows 机器的人工验收。当前不包含传统 SCP、端口转发、跳板机、自动同步或密码找回。
