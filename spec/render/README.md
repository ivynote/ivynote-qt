# 常青笔记 Markdown 渲染规格 v1

所有客户端（Web、Qt、Apple 以及以后的 Android）渲染笔记时遵守同一份规格：**结构完全一致，观感一致**，但不要求像素一致。各端用自己的原生排版引擎绘制，不嵌入 WebView。

本目录是规格的唯一来源：

| 文件 | 内容 |
|---|---|
| `README.md` | 本文：AST、样式参数的含义、布局规则、能力分级、体验要求 |
| `tokens.json` | 颜色、字体和逐节点的样式参数（版本号 `version`） |
| `fixtures/*.md` + `*.ast.json` | 一致性用例：每篇 Markdown 解析后必须得到的 AST |
| `reference/*.png` | 基准截图：Web 端渲染每个用例的结果（浅色/深色，2 倍图，正文宽 680），原生端对照检查观感 |
| `tools/reference.mjs` | 重新生成基准截图（需要 Chrome；`IVY_FONTCONFIG` 可为本次运行追加字体，如彩色 emoji） |

Web 端由 `tokens.json` **生成** CSS（`client/packages/ui/scripts/gen-render-css.mjs` 写入 `app.css` 中的 `@generated` 区域），`make lint`/`npm run check` 会检查生成结果是否最新。参考实现是 `client/packages/core/src/markdown/ast.ts`，用例由它生成。原生仓库把本目录原样复制到 `spec/render/`，用自己的解析器跑同一批用例。

## 1. 三层约定

1. **语义层（AST）**：解析结果必须与用例逐节点相等。哪些是标题、列表、表格、第几个任务对应源码的哪一行，各端完全一致。
2. **样式层（tokens）**：数值相同，含义按第 4 节换算。
3. **能力分级**：L0 必须实现；L1 可选，但未实现时必须按规定降级（第 6 节）。

## 2. AST v1

JSON 表示，字段顺序无关，比较时按 JSON 值深度相等。可选字段缺省时**不出现**（不写 `null`，表格对齐除外）。

### 2.1 文档

```text
doc        { type:"doc", version:1, locked?:true, properties?:[{key,value}], children:Block[] }
```

- `locked`：正文是密码加密笔记（客户端开发指南 8.4）时为 `true`，`children` 为空，`properties` 不出现。
- `properties`：front matter，按书写顺序；`value` 一律是显示文本（数组用 `, ` 连接，布尔为 `true`/`false`）。没有键时不出现。

### 2.2 块

| 节点 | 字段 |
|---|---|
| `heading` | `level` 1–6，`slug`，`children: Inline[]` |
| `paragraph` | `children: Inline[]` |
| `blockquote` | `children: Block[]` |
| `list` | `ordered`，`start`（仅有序列表，从首项编号取），`tight`，`children: item[]` |
| `item` | `task?: {checked, index}`，`children: Block[]` |
| `code` | `lang`（信息串第一个词，可为空串），`text` |
| `table` | `align: ("left"\|"center"\|"right"\|null)[]`，`head: Inline[][]`，`rows: Inline[][][]` |
| `rule` | 无 |
| `html` | `text`（原始 HTML 块，去掉末尾换行） |

### 2.3 行内

| 节点 | 字段 |
|---|---|
| `text` | `text` |
| `strong` / `em` / `del` | `children` |
| `mark` | `text`（`==高亮==`，内容不再解析） |
| `code` | `text` |
| `break` | 无（硬换行：行尾两个空格或反斜杠） |
| `html` | `text`（一个行内 HTML 标签，如 `<br>`、`<kbd>`） |
| `link` | `kind`，`href`，`id?`，`title?`，`children` |
| `wiki` | `target`，`heading?`，`alias?`（`[[目标#小节\|别名]]`，各段去首尾空白） |
| `image` | `src`，`alt`（纯文本），`title?`，`res?`（`ivy://res/<id>` 的 id） |
| `due` | `kind: "date"\|"repeat"\|"done"`，`date?`，`time?`，`rule?` |

`link.kind`：

| kind | 条件 | 点击 |
|---|---|---|
| `url` | `http:` `https:` `mailto:` `tel:` | 系统浏览器/邮件 |
| `note` | `ivy://note/<id>`，带 `id` | 打开笔记 |
| `res` | `ivy://res/<id>`，带 `id` | 文件卡片，打开附件 |
| `other` | 相对地址、`#片段` | 片段跳到本文标题，其余忽略 |
| `unsafe` | 其他任何协议（如 `javascript:`） | 只画文字（正文样式，不画成链接），不可点 |

### 2.4 规范化规则

各端解析器的差异在这里抹平，实现时逐条核对：

1. 方言：GFM（表格、删除线、任务列表、扩展自动链接），`breaks=false`；扩展 `==高亮==`、`[[双链]]`。
2. 换行统一成 `\n`。软换行留在 `text` 里作为 `\n`（绘制时当空格）；硬换行是 `break`。
3. 相邻 `text` 合并成一个；空 `text` 去掉。
4. 字符引用（`&amp;` `&#x4E2D;` 等）和反斜杠转义在 `text`、`mark`、`alt` 中解码；`code` 中保留原样（CommonMark 规定）。
5. `code` 块的 `text` 去掉末尾换行，不论是围栏还是缩进代码块。
6. 紧凑列表（`tight: true`）的项内容也是 `paragraph`，只是绘制时不加段落间距（第 5.3 节）。
7. 任务编号 `index` 按**源码顺序**从 0 开始，父任务先于子任务，只数 AST 里的任务项（代码块、HTML 块、段落里像任务的行都不算；引用里的任务算）。点击复选框按 `index` 找到该任务在源码中的行再切换（参考实现 `taskLines`、`toggleTask`），不能按“第 n 行像任务的文本”去数，否则会勾错行。行号从整篇笔记开头算，含 front matter。
8. `due` 只出现在任务项直属的 `paragraph` 中，从 `text` 里切出（客户端开发指南 9.4）：`📅 YYYY-MM-DD[ HH:MM]` → `date`，`🔁 every …` → `repeat`（`rule` 小写、空白合并），`✅ YYYY-MM-DD` → `done`。
9. `slug`：标题行内节点的纯文本（行内代码取内容，双链取别名或目标）→ 转小写 → 去首尾空白 → 去 HTML 标签 → 只留字母、数字、空白和 `-` → 空白串转 `-`。双链 `#小节` 用同一函数。
10. front matter 不进入 `children`；加密笔记不解析正文。

## 3. 一致性测试

- 每个 `fixtures/NN-name.md` 解析后与 `NN-name.ast.json` 深度相等。
- 原生端在单元测试里遍历目录比较，失败时打印第一个不同的路径（如 `children[3].children[0].text`）。
- 改动解析行为时：先改 `ast.ts`，`UPDATE_FIXTURES=1 npx vitest run ast` 重新生成，评审 JSON 的差异，再同步到原生仓库。
- 每个 fixture 里的每个任务：按 `index` 切换后重新解析，只有这个任务的勾选状态变了，其他任务不变（各端遍历 fixtures 测试，见 `09-task-index`）。
- 新发现的差异先补用例，再修实现。

## 4. tokens.json

### 4.1 单位

- **数字**是逻辑像素：Web 的 CSS px，Qt 的设备无关像素，Apple 的 pt。
- **`"1.6em"`** 这样的字符串相对字号：用在 `size` 上时相对**父级**字号（正文基准），用在其他长度上时相对**本节点**字号（CSS 的 em 规则）。
- **`"70vh"`** 是视口高度的百分比，只用于图片最大高度。
- `lineHeight` 是本节点字号的倍数，没有写时继承父级的倍数（不是继承像素值）。

### 4.2 颜色

- `"ink"`：`color.light`/`color.dark` 中的同名色；`"ivy/0.35"`：同名色加透明度；`"#ffffff"`：固定色；`"transparent"`。
- 主题切换只换色板，不重新解析。

### 4.3 字体

- `font.sans`/`serif`/`mono` 是回退链，各端取本机第一个存在的字体，链末是通用族。
- 每条链先列拉丁字体，再列中文字体：中文字体自带拉丁字形，排在前面会接管英文（Linux 上英文标题会变成 Noto Serif CJK 的细字形）。
- 中文字形必须跟随所在的族：衬线标题和引用里的汉字用衬线中文字体（宋体类），不能落到无衬线中文字体上。链中同时列出各平台的名字（如 Linux 上的 `Noto Serif CJK SC`），原生端设置回退时按族分别处理（Qt 用 `QFont::setFamilies` 加 `setStyleHint(QFont::Serif)`）。
- 字重只用 400、600、700。字形差异可以接受，回退顺序必须遵守。

### 4.4 基准字号与变体

- `prose.base.size` 是默认值；用户设置的字号（13–22）替换它，其余 `em` 值随之缩放，像素值不变。
- `variant.reading`：阅读模式、公开分享页，行距更松。
- `variant.compact`：小尺寸场景，如 AI 回答、悬浮预览。
- 变体只覆盖列出的字段，其余沿用 `prose`。

## 5. 布局规则

### 5.1 块间距

- 每个块有 `before`/`after`。**相邻两块的间距取前者 `after` 与后者 `before` 的较大值**（CSS 外边距折叠），不是相加。
- 文档首块的 `before` 和末块的 `after` 为 0。
- 没有上下内边距的容器（引用、列表、列表项）：首个子块的 `before` 与容器的 `before` 合并取大值，末个子块同理。代码块、表格、属性块有内边距或边框，不合并。

### 5.2 标题

`heading.N` 给出字体、字重、字号、行距和间距；没写的字段沿用正文。

### 5.3 列表

- 列表整体缩进 `indent`，标记（圆点或数字）画在缩进区内，颜色 `marker`。
- 相邻项之间 `itemGap`。嵌套列表的上下间距用 `nestedBefore`/`nestedAfter`。
- 紧凑列表：项内段落不加段落间距。松散列表：项内段落上下各 `itemGap`。
- 有序列表从 `start` 开始编号；任务项也占一个序号（不显示），后面的普通项照常递增。
- 任务项不画标记，复选框放在标记的位置（列表缩进起点），与文字间隔 `gap`。复选框边长 `box`，距行顶 `boxTop`，圆角 `radius`，描边 `border`（颜色 `borderColor`）；勾选后用 `checked` 填充，并画 `check` 色对勾。完成项**自己的**文字颜色为 `doneColor`，加删除线；它的子任务另起一行，与父任务文字左对齐，不继承完成样式。
- 预览中的复选框可点击，点击按 `index` 调用 `toggleTask`；历史版本等只读场景不可点击，但不能画成禁用的灰色。

### 5.4 行内

- 链接用 `link.color`，加 `thickness` 粗的下划线，下划线颜色 `underline`，距基线 `offset`，悬停时变为 `hoverUnderline`。
- 指向不存在笔记的双链用 `wikiMissing.color`，下划线为虚线；点击时新建该笔记。
- 行内代码：等宽字体，`size`，背景 `background`，圆角 `radius`，左右内边距 `padX`。原生端做不到内边距时，背景矩形至少左右各外扩 `padX`。
- `mark`：背景 `background`，圆角 `radius`。
- `due`：胶囊形标签，左侧留 `marginLeft`，颜色按状态取：`normal`、`today`（日期为今天）、`over`（已过期且未完成）、`repeat`、`done`（所在任务已完成或为 ✅ 日期）。文字由各端的 `describeDue`/`describeRepeat` 生成（“明天 09:00”“每月”）。
- 行内 `html`：`<br>`、`<br/>`、`<br />` 画成换行，其余见第 6 节。

### 5.5 代码块

等宽字体、固定字号 `size`（不随用户字号缩放）、圆角背景卡片，内边距 `padX`/`padY`。长行横向滚动或折行都可以，但不能截断。

### 5.6 引用

左侧画一条 `bar` 宽、`barColor` 色的竖线，竖线贯穿整个引用的高度；内容左缩进 `padLeft`，字体和颜色用 `font`/`color`。引用嵌套时竖线叠加。

### 5.7 分隔线

高 `height`，颜色 `color`，占满正文宽度。

### 5.8 图片与附件

- 图片是块级的：总是独占一行，左对齐；同一段落里的多张图片上下排列，图片前后的文字各自成行，间距按 `before`/`after` 与相邻块折叠。
- 图片只缩小不放大：宽度不超过正文宽度，高度不超过 `maxHeight`，保持比例，圆角 `radius`。
- 加载中或失败时显示高 `placeholderHeight`、颜色 `placeholder` 的占位块；失败时在占位块上显示提示，并支持重试。
- `image.res`：附件类型由宿主查询。`image` 类型画图片；`video`/`audio` 是 L1（见第 6 节）；`file` 类型和 `link.kind=res` 画成文件卡片：📎 加文件名，样式见 `fileCard`。
- 只加载 `ivy://res`（带令牌、由本机缓存）和 `https` 图片；其他协议的图片显示为链接。

### 5.9 表格

整表宽度随内容，超出正文宽度时横向滚动。单元格内边距 `padX`/`padY`，`border` 粗的边框（颜色 `borderColor`）。表头用 `headWeight`、`headColor`、`headBackground`。列对齐按 `align`，`null` 为左对齐。字号为 `size`，行高为 `lineHeight`。

### 5.10 属性块与提示

- `properties`：圆角背景卡片，上下间距 `before`/`after`（为 0，与后面的块间距只取后者的 `before`），每行“键 值”，键的颜色为 `keyColor`，最小宽度 `keyMinWidth`。
- `locked` 文档只显示一行提示（`notice` 样式）：“🔒 这篇笔记已用密码保护。”，解锁流程由各端的笔记页负责。

## 6. 能力分级

| 能力 | 级别 | 未实现时的降级 |
|---|---|---|
| 第 5 节列出的块和行内样式 | L0 | 不允许降级 |
| `code` 语言为 `mermaid` | L1 | 画成普通代码块 |
| `code` 语言为 `ivy-query` | L1 | `notice` 样式提示“笔记查询：在常青笔记中查看结果。” |
| `image` 的 `video`/`audio` 附件 | L1 | 文件卡片，点击用系统播放器打开 |
| 代码块语法高亮 | L1 | 单色 |
| `html` 块和除 `<br>` 外的行内 `html` | L1（只有 Web 实现：经过净化后渲染） | 原样显示源码文本，颜色 `muted`，不执行，不加载外部资源 |

## 7. 体验要求

样式之外，下面这些决定“好不好用”，各端都要做到：

- **不闪烁**：正文变化时增量更新，或整体替换但保留滚动位置；切换主题、字号只重排，不重新解析。
- **图片不跳动**：先用占位块（尺寸已知时按比例预留高度），加载完成后再替换；已加载的图片缓存在内存和磁盘。
- **长文流畅**：一万行以内的笔记滚动和打开都不卡顿；解析放在后台线程，或在 16 ms 内完成。
- **文字可选**：渲染结果可以选择和复制；复制时得到纯文本。
- **交互反馈**：链接有悬停态，复选框点击立刻更新显示，再写回源码同步。
- **无障碍**：标题有层级语义，图片朗读 `alt`，链接可以用键盘聚焦。

## 8. 各端实现建议

| | Web | Qt | Apple |
|---|---|---|---|
| 解析 | marked（参考实现） | md4c 事件流 → AST | swift-markdown（cmark-gfm）→ AST |
| 绘制 | 生成的 CSS | 由 AST 直接构建 `QTextDocument`（`QTextBlockFormat` 的边距和固定行高，`QTextFrame` 画代码块，`QTextTable` 画表格），竖线、复选框、胶囊用自绘 | `NSAttributedString` + TextKit 2，自定义布局片段画竖线、卡片和复选框；表格在 macOS 和 iOS 上都用附件视图（TextKit 2 不排 `NSTextTable`，用到它会退回 TextKit 1） |
| tokens | 生成到 `app.css` | 构建时由 `tokens.json` 生成头文件 | 构建时由 `tokens.json` 生成 Swift 常量 |

可以接受的差异：字形和抗锯齿、中文标点挤压、表格自动列宽的细节、行高中多余空间的上下分配（偏差 ≤ 2 px）。

## 9. 变更流程

1. 只改 `tokens.json` 或 `ast.ts`，然后运行生成脚本（改到观感时也重新生成基准截图）：`node client/packages/ui/scripts/gen-render-css.mjs`，以及 `UPDATE_FIXTURES=1 npx vitest run ast`（在 `client/packages/core` 下运行）。
2. 改到 AST 结构时提升 `version`，并在本文记录变化。
3. 原生仓库（ivynote-qt、ivynote-apple）在 `spec/render/` 放一份本目录（不含 `tools/`）的副本，另有 `spec/render/VERSION` 记录副本来自 ivynote 的哪个版本（最后一次改动规范的 commit 的 `git describe`）和 commit，以及文件的内容哈希；客户端关于页显示这个版本。本地每个 `make` 构建目标都先跑 `make sync-spec`：从同级目录 `../ivynote`（否则 GitHub 上的 `ivynote@main`，`IVYNOTE_SPEC_REF` 可指定）同步并更新 VERSION，同步出的改动和代码一起提交。CI 和发布构建不联网拉取，只校验已提交的副本与 VERSION 一致，发布的就是提交里锁定的那一版。
