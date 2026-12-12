# tio-gui 待办与优化建议

> 2026-09-14 复核，macOS 0.4.0 串口功能对齐与正式签名发布。
> 本文件仅保留未完成事项和待评估建议；已完成条目及过期发布状态已清除。
> 历史验收见 [软件验收记录](docs/acceptance.md)、[原生串口版说明](docs/serial-portable.md) 和 [0.3.6 发布记录](docs/releases/v0.3.6.md)。
> 功能实现保持 clean-room，不复制参考项目代码。

## P1 — 待完成验收

- [ ] 真实 Windows 安装及串口驱动/收发验收。
  - 已获用户 Windows 10 虚拟机截图确认：安装后可启动，中文、深色界面与四角显示正常。
  - 继续覆盖含空格路径启动、双标签、日志、卸载及配置保留。
  - 加验新版布局、中文/英文切换与重启记忆、系统/浅色/深色主题和四角（普通/最大化/缩放）。
  - 现有 Wine 冒烟不能替代真实 Windows；按 [硬件验收步骤](docs/serial-portable.md#hardware-acceptance) 记录系统、驱动、设备和结果。
- [ ] macOS 中文输入法组合输入人工验收。
  - 覆盖候选选择、组合取消、连续中文与中英文切换，检查实际发送字节无重复、无漏发。
  - 已有 UTF-8 commit / PTY 自动测试不能替代输入法实测。
- [ ] Windows/macOS 原生串口硬件验收。
  - USB 串口实际拔插、自动重连、非标准波特率、数据位/停止位/校验位、Break、DTR/RTS 与 RTS/CTS。
  - 验证断线前排队命令不重放；记录端口名称变化后的行为。
- [ ] Linux 串口硬件验收。
  - RS-485 电气波形与实体串口收发；现有 ioctl 模拟结果只作为软件验收依据。
- [ ] Linux AppImage 原生 FUSE 启动验收。
  - 0.3.6 已记录 extract-and-run 验收；FUSE 挂载路径尚未验证，需在具备 FUSE 的环境检查启动、串口收发和退出。

## P2 — 工程验证

原生串口日志队列与大日志搜索已完成验证，见[验收记录](docs/acceptance.md#wave-5a-native-logs-and-console-search)。

- [x] Wave 12C 已修复 Linux 中文大字号下的折叠视口高度和主窗口首次显示时的布局跳动，绘图窗口的操作键增加了内边距。XMODEM 超时后可排空最后的取消字节，慢速 PTY 回归通过 60/60 次。wmn 的 Native 55/55、VTE 49/49、acceptance 32/32 和 ASan+UBSan 22/22 全部通过。macOS Release 与 ASan+UBSan 各通过 58/58。Windows UCRT64 编译、导入表与安装包载荷已核验，19 项 Windows CTest 的原生执行及实体串口仍待验收。[Wave 12C 本地预检](docs/releases/v1.1.0-draft.md#wave-12c-local-preflight)

- [x] 串口解析器、Expect 状态机、快捷命令配置恢复、十万行滚屏搜索及二进制帧校验器已通过压力测试。macOS 的 ASan+UBSan 通过 55/55 项，pk4 的 Linux Native 通过 52/52 项、VTE 通过 45/45 项、acceptance 通过 32/32 项。Windows UCRT64 交叉编译与包内容已核验，原生运行仍待验收。[Wave 9B 预检](docs/releases/v1.1.0-draft.md#local-packaging-preflight)
- [x] 三端测试、打包、产物校验和提交溯源已接入[发布工作流](.github/workflows/release.yml)。手动触发生成 Actions artifacts。推送与 `VERSION` 完全匹配的标签后，全部检查通过才可创建草稿。已本地通过 actionlint 和 17 项门禁测试。
  - 首次 GitHub 托管端运行仍待验收。Windows 交叉打包需要仓库变量 `TIO_MINGW_DB_SHA256` 提供与 UCRT64 仓库快照匹配的可信摘要。

## P3 — 产品范围候选（待决定，不视为缺陷）

- [ ] 评估 Windows 原生串口版按 USB 稳定身份重连；macOS 0.4.0 已实现身份匹配，仍待实体适配器拔插验收。
- [ ] 评估 macOS 更低系统版本/Intel 支持，以及 Windows 发布者签名；macOS 0.4.0 已采用 Developer ID 签名和 Apple 公证，当前包为 Apple Silicon/macOS 26+。
- [ ] 按实际需求评估 Windows 功能对齐；macOS 已补齐发送序列、CRC/延迟快捷发送、Modbus、插件和文件传输，见 [0.4.0 验收](docs/macos-0.4.0-acceptance.md)。
- [ ] 如确有使用需求，再评估终端鼠标上报、更长滚屏缓存及 Windows VT/宽字符语义；macOS 0.4.0 已接入 libvterm。

## 维护约定

- 完成后把验证结果写入对应验收文档，再删除本文件中的条目。
- 新问题记录复现条件、影响和验收标准；建议与已确认缺陷分开描述。
- 软件模拟通过不等同真实硬件通过；记录未经验证的边界。
