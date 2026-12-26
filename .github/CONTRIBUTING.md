# 卡载模块合并规则 / Card module merge rule

启用下方规则后，合并到 `main` 前，最新提交必须通过 **Card module check**。

[PR 检查](workflows/card-module-pr.yml)在创建或重新打开非草稿 PR、将草稿标为可评审、向可评审的 PR 推送提交时运行。新提交或转回草稿会取消上一次检查。草稿不占用运行器。

修改 `extensions/` 下的非 Markdown 文件、`.gitattributes` 或卡载模块的两个工作流时，PR 检查会编译主、副核功能镜像并确认两个文件均非空。其他改动只检查文件范围。PR 检查跳过打包和上传。

[手动构建](workflows/build-card-modules.yml)和[发布流程](workflows/release.yml)会把功能镜像打包为 `Z72MAIN.BIN`、`Z72SMAIN.BIN`，与加载器 `Z72APP.BIN`、`Z72SLV.BIN` 和校验文件一起上传为 `z72-card-package`。请参阅[本地构建说明](../README.md#卡载模块)。

**维护者**　工作流合入 `main` 并成功运行一次后，在 **Settings → Rules → Rulesets → New ruleset → Import a ruleset** 导入[规则文件](rulesets/card-module-check.json)，确认状态为 **Active** 并点击 **Create**。仅提交 JSON 文件不会启用规则。启用后，PR 需与 `main` 同步，未经检查的提交也不能直接推送到 `main`。

## English

Once the ruleset below is active, the latest commit must pass **Card module check** before merging into `main`.

The [PR workflow](workflows/card-module-pr.yml) runs when a ready PR opens, reopens, receives a push or leaves draft. A new push or a return to draft cancels the previous run. Drafts use no runners.

Changes to non-Markdown files in `extensions/`, `.gitattributes` or either card module workflow trigger a PR build that verifies both feature images are nonempty. Other changes only run the file check. PR checks skip packaging and upload.

[Manual builds](workflows/build-card-modules.yml) and [releases](workflows/release.yml) package the feature images as `Z72MAIN.BIN` and `Z72SMAIN.BIN` and upload them with the `Z72APP.BIN` and `Z72SLV.BIN` loaders and checksums in `z72-card-package`. See the [local build instructions](../README.en.md#card-modules).

**Maintainers**　After the workflow lands on `main` and passes once, import the [ruleset](rulesets/card-module-check.json) under **Settings → Rules → Rulesets → New ruleset → Import a ruleset**. Confirm **Active** and click **Create**. Committing the JSON alone leaves enforcement off. The rule requires PRs to be up to date and blocks direct pushes of unchecked commits to `main`.
