---
name: git-commit
description: "规范化 Git 提交工作流。用于分析最新代码修改与会话历史，按结构化规范生成包含【新增功能】、【优化改进】、【Bug 修复】的中文 commit message，完成提交并推送到远程（push）。"
argument-hint: "可选附加说明，例如：并完成push / 仅提交核心改动"
user-invocable: true
disable-model-invocation: false
---

# 规范化 Git Commit 工作流

在执行提交任务时，严格按照以下步骤与结构化格式执行：

## 一、提交前检查流程

1. **检查当前状态**：
   - 运行 `git status` 与 `git diff --stat`，全面梳理工作区的所有修改文件与未跟踪文件。
   - 检查是否有开发临时文件（如 `.log`、临时脚本、输出缓存、测试生成的音视频或图片），必要时检查或更新 `.gitignore`，避免误提交无关资产。
2. **结合上下文提炼改动点**：
   - 查看代码 diff 与近期会话内容，梳理本次变更的具体意图。
   - 将变更归类到三个维度：
     - **新增功能**：新增特性、新组件、新模块、新能力支持。
     - **优化改进**：性能提升、容错强化、UI/UX 布局优化、提示词增强、代码重构、静默执行优化。
     - **Bug 修复**：逻辑缺陷修复、竞态条件解决、崩溃防护、资源泄露或残留清理。

## 二、提交信息规范（Commit Message Format）

提交日志必须采用结构化中文，格式如下：

```
<type>: <精炼的一句话总体概括>

【新增功能】
1. <功能模块名称或描述>：
   - <详细要点 1，明确涉及的关键文件或类>
   - <详细要点 2>

【优化改进】
1. <优化方向或模块名称>：
   - <具体优化手段与效果>

【Bug 修复】
1. <修复的具体缺陷与场景>。

Co-authored-by: Copilot <223556219+Copilot@users.noreply.github.com>
```

- `<type>` 常用类型：`feat`（新特性）、`fix`（Bug 修复）、`refactor`（重构）、`perf`（性能优化）、`chore`（构建/杂项）。如果同时包含新增与改进，首选 `feat`。
- 如果某一项（如【Bug 修复】）本次完全没有涉及，可省略该分类，但至少保留存在实际改动的分类。
- 结尾必须保留 `Co-authored-by` 协作标识。

## 三、Windows 环境安全提交步骤

在 Windows / PowerShell 环境中，通过命令行参数 `-m "..."` 传递多行中文常因编码转换导致乱码。**推荐做法**：
1. 先将组装好的完整 UTF-8 commit message 写入临时文件（如 `.git/COMMIT_MSG.txt`）。
2. 执行 `git commit -F .git/COMMIT_MSG.txt` 完成提交。
3. 立即清理临时文件 `Remove-Item .git/COMMIT_MSG.txt -Force`。

## 四、推送远程（Push）

提交成功后，**必须执行 push 将本地提交同步到远程**。按以下顺序操作：

1. **确认远程与追踪关系**：
   - `git remote -v` 查看远程名与地址（本项目远程名为 `github`）。
   - `git branch -vv` 确认当前分支及其上游追踪分支，并检查是否显示 `ahead N`。
   - 若当前分支没有上游，首次推送需建立追踪：`git push -u <remote> <branch>`。
2. **执行推送**：
   ```
   git push github main
   ```
   - 分支已存在上游时可直接 `git push`；不确定时始终显式写出 `<remote> <branch>` 更安全。
   - 推送前若 `ahead` 为 0，说明无新提交，可跳过。
3. **校验结果**：
   - `git log --oneline -2` 确认 HEAD 与远程同步。
   - `git status --short` 应为空（工作树整洁），且 `git branch -vv` 不再显示 `ahead`。

### 推送失败排查（按顺序）

| 报错 | 含义 | 处理方式 |
|---|---|---|
| `Connection was reset` / `Recv failure` | TLS 或链路被中断 | 先重试一次；仍失败则检查网络/代理 |
| `Failed to connect ... port 443` | 完全无法建立 TCP 连接 | 检查是否能访问 github.com，必要时配置代理 |
| `fatal: 'xxx' does not appear to be a git repository` | 远程名写错 | 用 `git remote -v` 核对名称 |
| `Updates were rejected`（non-fast-forward） | 远程有新提交 | 先 `git pull --rebase github main` 再 push，**禁止**直接 `--force` |
| 认证失败 `Authentication failed` | 凭据失效 | 更新 Git 凭据管理器中的 token，不要用 `-c` 传明文密码 |

诊断命令：
```
git remote -v
git branch -vv
Test-NetConnection github.com -Port 443 -InformationLevel Quiet
curl.exe -sS -o NUL -w "HTTP=%{http_code}`n" --max-time 20 https://github.com
```

- 若只是网络抖动，可加宽松参数重试一次：
  ```
  git -c http.version=HTTP/1.1 -c http.postBuffer=524288000 push github main
  ```
- **多次重试仍失败时，不要擅自修改远程地址、重置分支或强制推送**；应向用户报告具体报错与排查结论，由用户决定是否切换网络或配置代理。

### 重要约束

- 推送成功后必须清理临时文件（`.git/COMMIT_MSG.txt`）并核对 `git status` 为空。
- 绝不使用 `git push --force`（除非用户明确要求且已确认风险）。

