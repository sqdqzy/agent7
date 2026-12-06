# agent7

**Win7 32 位单文件 AI Agent —— 一个 exe，零运行时依赖，直接双击运行。**

云端大模型 API 驱动，能读写文件、执行命令行、联网搜索、截图并控制鼠标。
编译产物是一个 811 KB 的独立可执行文件，扔到任何一台 Windows 7 32 位机器上双击就能用，
不需要装 Python、不需要装运行库、不需要联网下载任何依赖。

```
agent7.exe   811,008 bytes
DLL 依赖     KERNEL32 / USER32 / GDI32 / ADVAPI32 / CRYPT32 / WS2_32 / msvcrt
             （全部为 Win7 系统自带）
SHA256       3b1b9aff6ba6566aa193339680fdce5e569686219498f5c4706f9889190b858b
```

### 下载

| 渠道 | 地址 |
|---|---|
| Gitee 直链（国内最快） | https://gitee.com/sqdqzy/agent7/releases/download/v1.0.0/agent7.exe |
| 下载页（GitHub Pages） | https://sqdqzy.github.io/tools/agent7/ |
| Pages 直链 | https://sqdqzy.github.io/tools/agent7/agent7.exe |
| GitHub Release | https://github.com/sqdqzy/agent7/releases/tag/v1.0.0 |

> Gitee 与 GitHub Pages 都走国内 CDN，实测下载 811 KB 的 exe 约 **2 秒**；
> GitHub Release 直链要经重定向，慢的时候要 30 秒。国内网络或 Win7 虚拟机里
> 优先用 Gitee 直链。

源码仓库：GitHub https://github.com/sqdqzy/agent7 ｜ Gitee https://gitee.com/sqdqzy/agent7

---

## 功能

| 工具 | 能力 |
|---|---|
| `file` | 创建 / 写入 / 读取 / 删除文件 |
| `cmd` | 执行 CMD / PowerShell 命令行 |
| `search` | 联网搜索并抓取网页正文 |
| `computer` | 屏幕截图、鼠标点击 |

界面提供 API URL / Key / 模型名三项配置，一键保存与「测试连接」。
屏幕操作期间程序自动隐藏自身窗口，**再次双击 exe 即可强制停止**正在进行的屏幕操作任务。

---

## 核心难点：Win7 的 TLS

这是本项目唯一真正棘手的地方，也是它和所有「Win7 上跑 AI Agent」方案的分水岭。

现代 API 端点（比如 NVIDIA 的 `integrate.api.nvidia.com`）在 TLS 1.2 下会优先选择
**ECDHE + AES-GCM** 套件，并**拒绝**不含前向保密的纯 RSA-CBC 套件。而 Windows 7 的
Schannel 只带 CBC 系列，且缺 KB3140245 时 TLS 1.2 支持不完整。

宿主端实测：

```
default(TLS1.2)              OK   TLSv1.2  ECDHE-RSA-AES128-GCM-SHA256
Win7-style ECDHE-CBC-SHA     OK   TLSv1.2  ECDHE-RSA-AES128-SHA256
Win7-style RSA-CBC-SHA       FAIL SSLZeroReturnError: TLS/SSL connection has been closed
```

也就是说：**即便把 12 个 cipher suite 子键全部写进注册表、重启 Win7，Schannel 依然
连不上。** 这不是配置问题，是 Schannel 本身的能力边界。

### 解法：内置 mbedTLS

放弃系统 TLS 栈，改用 [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 2.28.9 LTS，
静态链接进 exe。这带来三个好处：

1. **自带完整 TLS 1.2 栈**，不依赖系统 Schannel 和根证书存储
2. **自带 Mozilla CA bundle**（113 张根证书），通过 `tools/gen_cacert.py` 生成为 C 字符串内嵌
3. **真正零依赖** —— 整个 TLS 实现变成 exe 的一部分，不需要任何外部 DLL

代价是 exe 变大（85 KB → 811 KB），换来的是在 Win7 上真的能连上。

---

## 构建

### 依赖

- **WinLibs GCC 11.5 i686 MSVCRT**（免安装版）
  ⚠️ **不要用 TDM-GCC** —— 它的 NSIS 安装包在静默安装时会崩溃（0xC0000005）
  ⚠️ **不要用 UCRT 版工具链** —— Win7 没有 UCRT
- **Mbed TLS 2.28.9** 源码

### 步骤

```bat
:: 1. 拉取并编译 mbedTLS 静态库（i686）
tools\fetch_mbedtls.bat

:: 2. 生成内嵌的 CA 证书数组
python tools\gen_cacert.py

:: 3. 编译 agent7.exe
build.bat
```

`fetch_mbedtls.bat` 会自动完成下载、解压、用 `mingw32-make` 编译三个静态库，
产物落在 `vendor\mbedtls-2.28.9\library\`。

`build.bat` 里的最终链接命令：

```bat
gcc -std=gnu99 -m32 -D_WIN32_WINNT=0x0601 -Os -s -static -static-libgcc ^
    -o agent7.exe src\agent7.c src\net.c src\certs.c app.res ^
    -I"..\vendor\mbedtls-2.28.9\include" ^
    -L"..\vendor\mbedtls-2.28.9\library" ^
    -lmbedtls -lmbedx509 -lmbedcrypto ^
    -lws2_32 -lcrypt32 -ladvapi32 -luser32 -lgdi32 -lkernel32
```

（上面是在 `agent7\` 目录内执行时的路径；仓库根目录下的相对路径为 `agent7\src\...`。）

关键参数说明：

| 参数 | 作用 |
|---|---|
| `-m32` | 生成 32 位目标（Win7 x86） |
| `-D_WIN32_WINNT=0x0601` | 声明 Windows 7 API 基线，避免误用新系统函数 |
| `-static -static-libgcc` | 静态链接，不依赖任何运行时 DLL |
| `-Os -s` | 优化体积并去除符号表 |
| `-lmbedtls ...` | 静态链接 mbedTLS（含内置 TLS 栈与 CA bundle） |

---

## 使用

```
1. 把 agent7.exe 复制到 C:\Users\Public\
2. 双击运行（免安装，无运行时）
3. 填入 API URL / API Key / 模型名，点「保存」
4. 点「测试连接」验证连通性
5. 输入任务，点「发送」
```

再双击一次 exe，可强制中断正在进行的屏幕操作任务。

支持的配置示例（NVIDIA）：

```
URL    https://integrate.api.nvidia.com/v1
Model  nvidia/nemotron-3.5-super-vl-120b-a12b
```

配置文件保存在注册表 `HKCU\Software\Agent7`：

- `Url` / `Model` —— 明文
- `Key` —— 用 Windows **DPAPI**（`CryptProtectData`）加密后以 `REG_BINARY` 存放

这样 API Key 不会以明文躺在磁盘上。

---

## 中文显示

Win7 中文系统默认 ANSI 代码页是 936（GBK），直接写 UTF-8 字节会显示成乱码。
本程序的做法是：

- **程序内部字符串一律 UTF-8**
- **Win32 界面全部走 Unicode API**（`CreateWindowExW` / `LB_ADDSTRINGW` / `SendMessageW` / `MessageBoxW` / `GetWindowTextW`）
- 源码里的中文字面量用 `W()` 包一层（内部做 `MultiByteToWideChar(CP_UTF8)`）
- 发给 API 的 JSON 保持标准 UTF-8

这样在任何系统区域设置下中文都能正常显示。

---

## 代码结构

```
.
├── src/
│   ├── agent7.c      主程序：UI、配置、工具调度、agent 主循环
│   ├── agent7.h      公共声明
│   ├── net.c         mbedTLS HTTPS 传输层（核心）
│   ├── httpw.c       WinHTTP 传输层（历史保留，已不参与编译）
│   └── certs.c       自动生成：内嵌的 Mozilla CA bundle
├── tools/
│   ├── fetch_mbedtls.bat  下载并编译 mbedTLS 静态库
│   ├── gen_cacert.py      生成 certs.c
│   ├── make_iso.py        制作注入用 ISO9660 镜像
│   ├── test_tls.c         宿主端 TLS 层自测程序
│   └── vm-debug/          Hyper-V 虚拟机调试脚本
├── vendor/
│   └── cacert.pem         Mozilla CA bundle（生成 certs.c 的源）
├── release/
│   └── agent7.exe         预编译产物，可直接下载使用
├── app.rc / app.manifest  版本资源与 Win7 兼容性清单
└── build.bat              一键编译
```

`net.c` 里几个容易踩的坑（mbedTLS 2.28 API）：

```c
/* 2.28 必须显式设置 BIO，1.x 是自动的 —— 漏掉会得到
   MBEDTLS_ERR_SSL_BAD_INPUT_DATA (-0x7100) */
ret = mbedtls_ssl_setup(&t->ssl, &t->conf);
if (ret != 0) { g_tls_err = ret; return 0; }
mbedtls_ssl_set_bio(&t->ssl, &t->net,
                    mbedtls_net_send, mbedtls_net_recv, mbedtls_net_recv_timeout);

/* 2.28 的 mbedtls_net_connect 需要第 4 个参数 */
mbedtls_net_connect(&t->net, u->host, u->port, MBEDTLS_NET_PROTO_TCP);

/* 主机名校验（IP 直连时跳过） */
if (!is_ip_literal(u->host))
    mbedtls_ssl_set_hostname(&t->ssl, u->host);
```

---

## 错误可观测性

连接失败时日志会给出**精确的错误码和失败阶段**，而不是一句笼统的「连接失败」：

```
连接失败：TLS 握手 失败，错误码 -3095 —— TLS 握手失败：证书校验失败
```

阶段划分：`解析 URL` / `TCP 连接` / `TLS 握手` / `发送请求` / `读取响应`。

---

## 已知限制

- 截图目前落盘为 BMP，尚未改用 WIC 编码 PNG 并直接作为图片消息发给模型
- 命令行超时只终止主进程，尚未处理完整进程树
- 搜索引擎 URL 目前硬编码，尚不可配置

---

## License

MIT
