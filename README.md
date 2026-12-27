# OpenCLI

> 一个面向 Windows 10+ 的轻量级、彩色、可脚本化 Flow Shell。\\
> 版本：`1.0.0`\\
> 可执行程序名称：`ocl`\\
> 核心运行时：`opencli\_core.dll`

OpenCLI 是一个使用 C++ 实现的命令行
Shell。它提供交互式终端、脚本执行、变量与环境变量、命令别名、条件分支、循环、管道、重定向，以及一组用于文件管理和文本处理的内置命令。它还内置
Markdown 渲染和 JSON 格式化能力。

本文档依据当前仓库中的头文件和源代码编写。压缩包目前包含 `include/` 与
`src/` 源码，但没有提供 `CMakeLists.txt`、Visual Studio
工程、Makefile、预编译二进制或自动化测试。因此，本文可以说明源码中已经实现的接口和命令，但不能据此保证某个编译命令可直接构建成功。构建章节会明确标出这一点。

\---

## 目录

* [项目简介](#项目简介)
* [主要特性](#主要特性)
* [运行环境与项目状态](#运行环境与项目状态)
* [目录结构](#目录结构)
* [安装与启动](#安装与启动)
* [命令行参数](#命令行参数)
* [交互式终端](#交互式终端)
* [Flow Shell 语法](#flow-shell-语法)

  * [命令与参数](#命令与参数)
  * [引号与注释](#引号与注释)
  * [管道](#管道)
  * [命令串联](#命令串联)
  * [重定向](#重定向)
  * [变量与参数展开](#变量与参数展开)
  * [命令替换](#命令替换)
  * [变量赋值与捕获](#变量赋值与捕获)
  * [条件分支](#条件分支)
  * [循环](#循环)
  * [通配符与路径](#通配符与路径)
* [内置命令参考](#内置命令参考)
* [Slash Action](#slash-action)
* [主题与输出格式](#主题与输出格式)
* [脚本使用](#脚本使用)
* [外部程序调用](#外部程序调用)
* [C/C++ 集成接口](#cc-集成接口)
* [常见使用示例](#常见使用示例)
* [限制与注意事项](#限制与注意事项)
* [安全建议](#安全建议)
* [许可证](#许可证)

\---

## 项目简介

OpenCLI 的目标是提供一个开发者友好的 Windows 命令行环境。它不是 Windows
CMD 或 PowerShell 的语法兼容层，而是拥有自己解析器和运行时的 Shell。

其核心语言称为 **Flow**。Flow 将常见 Shell 能力组合成简洁的语法：

``` flow
echo "hello" |> /md
let $files = ls
when test -d src {
    echo "source directory exists"
} else {
    echo "source directory is missing"
}
```

OpenCLI 同时提供两种使用方式：

1. **交互模式（REPL）**：启动 `ocl` 后，在提示符中逐条输入命令。
2. **非交互模式**：通过 `-c` 执行一段 Flow 源码，或通过 `-f`
执行脚本文件，也可以把标准输入重定向给 `ocl`。

\---

## 主要特性

### Shell 与 Flow 语言

* 交互式 REPL。
* 多语句执行与多行代码块。
* 管道运算符 `|` 和 `|>`。
* 条件执行运算符 `\&\&`、`||`。
* 输出、追加、输入和错误流重定向。
* `let` 输出捕获、`when` 条件分支和 `for` 循环。
* Shell 变量、导出变量和命令别名。
* `$0`、`$1` 至 `$9`、`$#`、`$?` 等特殊变量。
* 双引号变量展开、单引号原样文本和 `$(...)` 命令替换。
* 通配符展开和 `\~` 家目录展开。

### 终端体验

* ANSI 24 位颜色输出。
* `aurora`、`ember`、`mono` 三种主题。
* 根据终端宽度调整输出。
* 交互式行编辑、历史记录、反向历史搜索和 Tab 补全。
* 输入高亮、窗口尺寸变化时的行重排。
* UTF-8 输入输出处理。

### 内置工具

* 文件与目录：`ls`、`tree`、`find`、`mkdir`、`cp`、`mv`、`rm`、`touch`、`stat`
等。
* 文本处理：`cat`、`grep`、`sort`、`uniq`、`cut`、`tr`、`head`、`tail`、`wc`
等。
* 输出格式：`md` / `markdown` 和 `json`。
* Shell 管理：`alias`、`set`、`export`、`unset`、`history`、`theme`
等。

### 可嵌入运行时

项目提供 C ABI 和 C++ RAII 包装，可把 OpenCLI 运行时嵌入其他 Windows
程序。公开接口包括执行源码/脚本、设置输出回调、配置主题和宽度、管理历史、补全以及查询内置命令列表。

\---

## 运行环境与项目状态

### 平台

当前源码明确面向 **Windows 10 及更新版本**：

* 使用 Windows API 处理控制台、文件属性、进程创建和环境变量。
* 外部程序通过 Windows 的可执行文件搜索规则（包括 `PATH` /
`PATHEXT`）定位。
* 交互式行编辑直接使用 Windows Console API。

因此，不能把当前源码视为可直接在 Linux 或 macOS 编译运行的跨平台实现。

### 当前压缩包包含什么

当前提供的源码包包括：

* `include/opencli/opencli.h`
* `src/` 下的解析器、运行时、内置命令、终端编辑器、Markdown/JSON
格式化和辅助模块。

当前压缩包未包含：

* 构建系统文件（例如 `CMakeLists.txt` 或 `.sln`）。
* 预编译的 `ocl.exe`。
* 预编译的 `opencli\_core.dll`。
* 安装程序或包管理器配置。
* 测试目录或 CI 配置。

**所以：**
如果你拿到的是这个源码压缩包，需要先补充或恢复项目的构建工程，才能生成可执行文件和动态库。不要把下面的命令行示例误认为压缩包内已经附带了可运行的
`ocl.exe`。

\---

## 目录结构

``` text
OpenCLI/
├─ include/
│  └─ opencli/
│     └─ opencli.h          # 对外公开的 C ABI 与 C++ Runtime 包装
└─ src/
   ├─ builtins.cpp          # Shell、文件、UI 类内置命令及命令注册表
   ├─ builtins.hpp          # 内置命令声明
   ├─ builtins\_impl.hpp     # 内置命令实现所用的内部接口
   ├─ builtins\_text.cpp     # 文本处理与逻辑类内置命令
   ├─ cli.cpp               # ocl 命令行入口、参数解析与 REPL 主循环
   ├─ completion.cpp        # 命令和路径补全
   ├─ jsonfmt.cpp           # JSON 格式化实现
   ├─ jsonfmt.hpp
   ├─ lexer.cpp             # Flow 词法分析与源代码预处理
   ├─ lexer.hpp
   ├─ line\_editor.cpp       # Windows 控制台行编辑器
   ├─ line\_editor.hpp
   ├─ markdown.cpp          # Markdown 渲染实现
   ├─ markdown.hpp
   ├─ parser.cpp            # Flow 语法解析、别名展开
   ├─ parser.hpp
   ├─ pathutil.cpp          # 路径、通配符及文件辅助函数
   ├─ pathutil.hpp
   ├─ process.cpp           # Windows 外部进程启动
   ├─ process.hpp
   ├─ runtime.cpp           # 变量展开、语句执行、管道和重定向
   ├─ runtime.hpp
   ├─ theme.cpp             # 主题定义与 ANSI 颜色
   ├─ theme.hpp
   ├─ utf8.cpp              # UTF-8 / UTF-16 转换等辅助实现
   └─ utf8.hpp
```

### 模块职责概览

模块                  职责

\---

`cli.cpp`             解析命令行参数，选择命令/脚本/REPL/标准输入执行路径
`lexer.cpp`           将源代码拆分为词法单元，处理引号、运算符和语句边界
`parser.cpp`          将词法单元解析为命令、管道、捕获、条件和循环结构
`runtime.cpp`         变量展开、命令分派、内置命令执行、管道与重定向
`builtins.cpp`        Shell 管理、文件操作、主题、Markdown/JSON 等命令
`builtins\_text.cpp`   文本处理、逻辑测试和路径字符串类命令
`process.cpp`         查找并启动外部 Windows 程序
`line\_editor.cpp`     REPL 输入、光标移动、历史浏览和快捷编辑
`completion.cpp`      Tab 补全候选项
`markdown.cpp`        将 Markdown 转为带颜色的终端文本
`jsonfmt.cpp`         JSON 解析、校验和格式化
`theme.cpp`           主题配色
`utf8.cpp`            UTF-8 与 Windows 宽字符转换

\---

## 安装与启动

### 方式一：使用已构建版本

如果你从项目发布页或其他可信渠道获得了完整发行包，通常应能找到：

``` text
ocl.exe
opencli\_core.dll
```

将二者放在同一目录，或者确保 DLL 位于 Windows
可搜索到的位置。然后在该目录打开终端：

``` powershell
.\\ocl.exe --version
.\\ocl.exe --help
```

如果希望在任意目录执行 `ocl`，可将程序目录加入用户或系统 `PATH`。

> 当前源码 ZIP 本身没有包含上述二进制文件，因此不能仅靠解压就启动
> OpenCLI。

### 方式二：从源码构建

当前源码包没有提供正式构建配置。构建者需要先建立适用于 Windows 的 C++
工程，并将 `src/` 中的实现文件纳入工程。

从源码结构和头文件可以确认的构建目标至少包括：

* CLI 可执行程序：`ocl.exe`。
* 核心动态库：`opencli\_core.dll`，其导出接口由
`include/opencli/opencli.h` 声明。

构建工程还需要正确设置：

* Windows SDK 与 C++ 编译器。
* C++17 或更新标准（源码使用 `std::filesystem`、`std::string\_view`
等特性）。
* `include/` 为头文件搜索目录。
* DLL 构建时定义 `OPENCLI\_BUILDING`，以导出公开 C ABI。
* CLI 与核心库之间的链接关系。
* Windows 系统库依赖（源码使用 Windows
API；具体链接项应由实际工程和编译器诊断确认）。

由于没有项目文件，本文不提供未经验证的 `cmake --build` 或 `cl.exe`
一键命令。建议先补齐构建配置，再在干净的 Windows 10/11 环境进行 Debug 和
Release 构建。

### 启动交互式 Shell

``` powershell
ocl
```

### 执行一条命令

``` powershell
ocl -c "echo 'Hello, OpenCLI'"
```

### 执行脚本

``` powershell
ocl -f .\\scripts\\demo.ocl
```

也可以把脚本路径作为位置参数：

``` powershell
ocl .\\scripts\\demo.ocl
```

\---

## 命令行参数

命令行程序名称为 `ocl`。

``` text
ocl \[OPTIONS] \[SCRIPT.ocl \[ARGS...]]
ocl \[OPTIONS] COMMAND \[ARGS...]
ocl -c "SOURCE"
```

参数                       说明

\---

`-c`, `--command SOURCE`   执行一段 Flow 源码，然后退出
`-f`, `--file PATH`        执行指定脚本文件
`-i`, `--interactive`      强制进入交互式 REPL
`-w`, `--width N`          设置输出宽度，运行时限制在 20 到 500 列
`--color auto`             自动决定是否启用颜色（默认）
`--color always`           强制启用 ANSI 颜色
`--color never`            禁用颜色
`--theme NAME`             启动时选择 `aurora`、`ember` 或 `mono`
`--no-banner`              交互模式下隐藏启动横幅
`--no-history`             不读取或写入历史文件
`-h`, `--help`             显示帮助
`-V`, `--version`          显示版本信息
`--`                       结束选项解析，后续内容按位置参数处理

宽度也可以写成：

``` powershell
ocl --width=100
```

### 示例

``` powershell
# 显示帮助
ocl --help

# 显示版本
ocl --version

# 指定主题启动
ocl --theme ember

# 禁用颜色
ocl --color never

# 执行一段源码并指定输出宽度
ocl --width 100 -c "ls -la"

# 执行脚本并传递参数
ocl -f .\\build.ocl Debug x64
```

`-c` 和 `-f` 不能同时使用。指定 `-c` 或 `-f`
后，后续命令行参数会作为命令/脚本的位置参数传递，而不再作为 OpenCLI
自身选项解析。

\---

## 交互式终端

OpenCLI 的交互模式是 REPL（Read-Eval-Print
Loop）：读取一行输入，解析并执行，再显示结果和下一次提示符。

### 输入编辑功能

源码中的行编辑器实现了以下能力：

* 左右方向键移动光标。
* 上下方向键浏览历史。
* `Ctrl+R` 反向搜索历史。
* `Tab` 补全。
* 粘贴剪贴板文本。
* UTF-8 字符输入与 Windows 控制台宽字符处理。
* 终端窗口大小变化时重新布局输入行。

具体按键细节可能受 Windows Terminal、传统控制台宿主和终端设置影响。

### 多行输入

当输入包含尚未闭合的引号、Flow
代码块或方括号结构，或行尾需要继续时，REPL 会继续读取后续行。

例如：

``` flow
when test -d src {
    echo "found src"
} else {
    echo "src not found"
}
```

\---

## Flow Shell 语法

以下语法说明来自当前解析器和运行时实现。Flow 不是 PowerShell 语法；在
OpenCLI 中应使用本文列出的运算符和内置命令。

### 命令与参数

普通命令由命令名和参数组成：

``` flow
echo hello
pwd
ls -la
```

内置命令由 OpenCLI 自己执行；无法匹配内置命令时，运行时会尝试从 Windows
`PATH` / `PATHEXT` 中查找外部程序。

### 引号与注释

**单引号**用于保留原始文本：

``` flow
echo 'This is literal text'
```

**双引号**允许变量展开：

``` flow
set USER\_NAME=OpenCLI
echo "Hello, $USER\_NAME"
```

反斜杠可用于转义；`echo -e` 还支持对输出文本中的转义序列进行解释。

注释以 `#` 开始：

``` flow
# 这是注释
echo "this command runs"
```

如果 `#` 出现在需要作为普通文本传递的内容中，应根据上下文使用引号。

### 管道

使用 `|` 或 `|>` 将前一个命令的标准输出传给下一个命令的标准输入：

``` flow
cat README.md | grep OpenCLI
```

``` flow
echo "hello" |> /md
```

`|>` 是 Flow 风格的可视化管道写法，与 `|` 具有相同的管道用途。

多个阶段可以连续连接：

``` flow
cat access.log | grep ERROR | sort | uniq
```

管道传递的是文本标准输入/输出，不是结构化对象管道。

### 命令串联

`;` 用于顺序执行多条语句：

``` flow
pwd; ls; echo done
```

`\&\&` 表示前一项成功（退出状态为 `0`）时继续执行：

``` flow
mkdir output \&\& echo "directory created"
```

`||` 表示前一项失败（退出状态非 `0`）时执行后续项：

``` flow
test -d output || echo "output directory does not exist"
```

### 重定向

解析器支持以下重定向形式：

语法         含义

\---

`> FILE`     将标准输出写入文件（覆盖）
`>> FILE`    将标准输出追加到文件
`< FILE`     从文件读取标准输入
`2> FILE`    将标准错误写入文件（覆盖）
`2>> FILE`   将标准错误追加到文件
`\&> FILE`    将标准输出和标准错误写入同一文件（覆盖）
`\&>> FILE`   将标准输出和标准错误追加到同一文件
`2>\&1`       将标准错误合并到标准输出

示例：

``` flow
echo "hello" > hello.txt
echo "another line" >> hello.txt
cat < hello.txt
grep ERROR app.log 2> grep-errors.txt
```

文件重定向会产生真实的文件读写行为。覆盖写入前请确认目标路径。

### 变量与参数展开

变量名由字母或下划线开头，后续可包含字母、数字和下划线。

``` flow
set PROJECT=OpenCLI
echo $PROJECT
echo ${PROJECT}
```

运行时支持的特殊变量包括：

变量            含义

\---

`$0`            脚本名
`$1` ... `$9`   第 1 到第 9 个位置参数
`$#`            位置参数数量
`$?`            上一条命令的退出状态

示例：

``` flow
echo "script: $0"
echo "first argument: $1"
echo "argument count: $#"
echo "last status: $?"
```

未加引号的变量展开会参与字段拆分和通配符处理；双引号内的展开会作为一个字段保留。编写带空格的路径或参数时，优先使用双引号：

``` flow
cat "folder name/notes.txt"
```

### 命令替换

`$(...)` 可执行括号内的命令/管道，并将其输出用于当前参数展开：

``` flow
echo "Current directory: $(pwd)"
```

也可用于捕获命令结果：

``` flow
echo "Files: $(ls)"
```

命令替换适合小型文本结果。对于大量输出，更建议使用管道或 `let` 捕获。

### 变量赋值与捕获

使用 `set` 设置 Shell 变量：

``` flow
set NAME=OpenCLI
set MODE=development
echo "$NAME ($MODE)"
```

使用 `let` 将一条命令或管道的输出捕获到变量：

``` flow
let $listing = ls
echo "$listing"
```

也可以在管道末尾使用 `=>`：

``` flow
ls => $listing
```

两种形式都用于保存管道输出，变量名不需要预先声明。

### 条件分支

`when` 根据条件命令的退出状态判断分支：

* 退出状态 `0`：条件成立，执行 `when` 后面的代码块。
* 非 `0`：条件不成立，执行 `else` 代码块（如果存在）。

``` flow
when test -d src {
    echo "src exists"
} else {
    echo "src is missing"
}
```

可以使用 `else when` 形成连续分支：

``` flow
when test -d src {
    echo "source directory"
} else when test -d include {
    echo "include directory"
} else {
    echo "no expected directory"
}
```

`when` 的条件部分可以是命令链/管道，因此也可以使用 `\&\&`、`||` 组织判断。

### 循环

**遍历单词列表或通配符结果：**

``` flow
for $file in \*.md {
    echo "Markdown file: $file"
}
```

``` flow
for $name in alpha beta gamma {
    echo "$name"
}
```

**遍历管道输出的行：**

``` flow
for $line in \[ls] {
    echo "entry: $line"
}
```

方括号中的命令链会执行，其输出按行拆分，再逐行赋给循环变量。

循环控制：

``` flow
for $file in \*.txt {
    when test -f "$file" {
        echo "file: $file"
    }
}
```

* `break`：退出最内层循环。
* `continue`：跳过当前迭代，进入下一轮。

### 通配符与路径

运行时会对未加引号的参数执行通配符展开，常见用法：

``` flow
ls \*.cpp
cat docs/\*.md
```

路径开头的 `\~` 会展开为用户家目录路径。含空格的路径应加引号：

``` flow
cd "C:/Program Files"
```

OpenCLI 使用自己的当前工作目录状态；`cd`
会改变后续相对路径解析所使用的目录。

\---

## 内置命令参考

所有内置命令都可以通过 `help` 查询用法：

``` flow
help
help grep
help ls
help md
```

也可以在命令名前加 `/`，作为对应的 slash action 使用，例如
`/md`、`/json`、`/ls`。

### Shell 管理

\---

命令                    用法                         说明

\---

`alias`                 `alias \[NAME\[=VALUE]...]`    列出、定义或查询别名

`unalias`               `unalias NAME...` /          删除指定别名或全部别名
`unalias -a`

`set`                   `set \[NAME=VALUE...]`        列出或设置 Shell 变量

`unset`                 `unset NAME...`              删除 Shell 变量或导出变量

`export`                `export \[NAME\[=VALUE]...]`   设置导出变量，供子进程使用；不带参数时列出

`env`                   `env`                        列出导出的环境变量

`cd`                    `cd \[PATH|-]`                切换当前目录

`pwd`                   `pwd`                        显示当前目录

`history`               `history \[-c] \[N]`           显示历史、限制显示条数或清空历史

`help`                  `help \[BUILTIN]`             显示语法和命令帮助

`exit`                  `exit \[CODE]`                退出 Shell 或脚本并设置退出码

`version`               `version`                    显示版本和运行时信息

`which`                 `which COMMAND...`           定位内置命令、别名或 PATH 中的程序

`break`                 `break`                      退出最内层循环

## `continue`              `continue`                   继续下一轮循环

#### 别名示例

``` flow
alias ll='ls -al'
ll
unalias ll
```

别名在命令位置展开。定义时建议使用引号包裹完整替换内容。

#### 环境变量示例

``` flow
export APP\_ENV=development
env
```

导出变量会进入外部子进程的环境。普通 `set` 变量用于当前 OpenCLI Shell
的变量展开；若需要外部程序读取，应使用 `export`。

### 文件与目录

\---

命令                    用法                                                                                  说明

\---

`basename`              `basename PATH \[SUFFIX]`                                                              去掉目录部分和可选后缀

`dirname`               `dirname PATH`                                                                        输出路径的目录部分

`ls`                    `ls \[-alhrRF1d] \[PATH...]`                                                            列出目录内容，支持长格式、隐藏项、递归等选项

`tree`                  `tree \[-a] \[-L DEPTH] \[PATH]`                                                         以树状结构显示目录

`find`                  `find \[PATH...] \[-name GLOB] \[-iname GLOB] \[-type f|d] \[-maxdepth N] \[-mindepth N]`   遍历目录并筛选路径

`mkdir`                 `mkdir \[-p] DIRECTORY...`                                                             创建目录

`rmdir`                 `rmdir DIRECTORY...`                                                                  删除空目录

`rm`                    `rm \[-rf] FILE...`                                                                    删除文件或目录树

`cp`                    `cp \[-r] SOURCE... DEST`                                                              复制文件或目录

`mv`                    `mv SOURCE... DEST`                                                                   移动或重命名

`touch`                 `touch FILE...`                                                                       创建文件或更新修改时间

`stat`                  `stat FILE...`                                                                        显示类型、模式、大小和修改时间

## `realpath`              `realpath PATH...`                                                                    输出解析后的绝对路径

示例：

``` flow
pwd
ls -al
tree -L 2 .
find src -name "\*.cpp"
mkdir -p build
cp -r src backup-src
stat README.md
realpath .
```

**删除操作提醒：** `rm` 是真实文件删除命令。使用 `rm -r` 或 `rm -rf`
前请确认路径，尤其不要在不确定当前目录时使用递归删除。

### 文本处理

\---

命令                    用法                                                   说明

\---

`cat`                   `cat \[-n|-b] \[FILE...]`                                输出文件内容或标准输入

`head`                  `head \[-n N|-c N] \[FILE...]`                           输出开头若干行或字节

`tail`                  `tail \[-n N|-c N] \[FILE...]`                           输出末尾若干行或字节

`wc`                    `wc \[-lwc] \[FILE...]`                                  统计行、词和字节

`grep`                  `grep \[-ivnclqFE] \[-e PATTERN]... PATTERN \[FILE...]`   使用正则或固定字符串搜索行

`sort`                  `sort \[-rnuf] \[FILE...]`                               排序，支持逆序、数字、去重和忽略大小写等模式

`uniq`                  `uniq \[-cdi] \[FILE]`                                   过滤相邻重复行

`cut`                   `cut -d DELIM -f LIST \[FILE...]`                       按分隔符选择字段

`tr`                    `tr \[-d] \[-s] SET1 \[SET2]`                             转换、删除或压缩字符

## `echo`                  `echo \[-n] \[-e] \[TEXT...]`                             输出文本

示例：

``` flow
cat notes.txt
cat -n notes.txt
head -n 20 app.log
tail -n 50 app.log
wc -l \*.cpp
grep -in "TODO" src/\*.cpp
grep -F "exact text" README.md
cat names.txt | sort | uniq
```

文本命令可读取文件，也可在支持标准输入的情况下接收管道内容。

### 逻辑与测试

命令      用法          说明

\---

`test`    `test EXPR`   计算文件、字符串和整数表达式
`\[`       `\[ EXPR ]`    `test` 的方括号形式
`true`    `true`        返回状态 `0`
`false`   `false`       返回状态 `1`

示例：

``` flow
test -d src
\[ -f README.md ]
true \&\& echo "success"
false || echo "fallback"
```

`test` 支持的具体表达式以当前实现为准；需要精确了解时可查看
`src/builtins\_text.cpp` 中 `cmd\_test` 的实现。

### UI 与格式化

\---

命令                    用法                               说明

\---

`theme`                 `theme \[NAME]`                     查看或切换主题

`clear`                 `clear`                            清屏

`cls`                   `cls`                              `clear` 的 Windows
风格别名

`md`                    `md \[--width N] \[FILE...]`         将 Markdown
渲染为带颜色的终端文本

`markdown`              `markdown \[--width N] \[FILE...]`   `md` 的完整命令名

## `json`                  `json \[-c|--compact] \[FILE...]`    校验并格式化 JSON

示例：

``` flow
theme
theme ember
cat README.md | md
md --width 100 README.md
cat config.json | json
json --compact config.json
```

\---

## Slash Action

OpenCLI 的内置命令也可以写成以 `/` 开头的 action
名称。它们并不是另一套独立命令实现，而是映射到同一个内置命令注册表。

例如：

``` flow
/md README.md
/json config.json
/ls -la
/grep "OpenCLI" README.md
```

帮助中列出的所有内置命令均可使用对应的 `/name` 形式。运行时 API 也提供
`ocl\_action\_names()`，返回以换行分隔的 action 名称列表。

\---

## 主题与输出格式

OpenCLI 当前注册了三种主题：

主题       说明

\---

`aurora`   默认主题
`ember`    暖色系主题
`mono`     单色主题

交互模式中切换：

``` flow
theme aurora
theme ember
theme mono
```

启动时指定：

``` powershell
ocl --theme mono
```

颜色控制：

``` powershell
ocl --color auto
ocl --color always
ocl --color never
```

* `auto`：根据运行环境决定是否启用颜色。
* `always`：始终输出 ANSI 颜色序列。
* `never`：输出纯文本。

Markdown
渲染器支持标题、强调、列表、任务列表、引用、围栏代码块及语法高亮、表格、链接和分隔线等常见
Markdown 结构。终端渲染效果取决于终端对 ANSI 控制序列和字符宽度的支持。

JSON 命令用于解析/校验 JSON 并输出格式化结果；`-c` / `--compact`
用于紧凑输出。

\---

## 脚本使用

OpenCLI 脚本可以使用 `.ocl`
作为文件扩展名（这是示例约定；源码执行入口按文件路径读取内容，并不依赖必须使用该扩展名）。

### 示例脚本

创建 `hello.ocl`：

``` flow
# hello.ocl
echo "Hello from OpenCLI"
echo "Script: $0"
echo "First argument: $1"
echo "Argument count: $#"
```

执行：

``` powershell
ocl -f .\\hello.ocl Alice
```

### 一个稍完整的脚本

``` flow
# inspect.ocl
echo "Working directory:"
pwd

when test -d src {
    echo "src directory found"
    echo "C++ source files:"
    find src -name "\*.cpp"
} else {
    echo "src directory not found"
}

echo "Script completed with status: $?"
```

### 使用循环处理文件

``` flow
for $file in \*.md {
    echo "Rendering: $file"
    md "$file"
}
```

### 捕获命令输出

``` flow
let $current\_dir = pwd
let $source\_files = find src -name "\*.cpp"

echo "Directory: $current\_dir"
echo "Sources:"
echo "$source\_files"
```

### 从标准输入执行

当输入被重定向而不是来自交互式控制台时，CLI
会读取标准输入作为脚本内容。例如：

``` powershell
Get-Content .\\script.ocl | ocl
```

也可以把其他程序输出传入某个内置 action：

``` powershell
type .\\README.md | ocl /md
type .\\config.json | ocl /json
```

\---

## 外部程序调用

如果命令名不是 OpenCLI 内置命令，运行时会尝试从 `PATH` 和 `PATHEXT` 查找
Windows 外部程序。源码中的查找逻辑识别常见的
`.exe`、`.com`、`.bat`、`.cmd` 扩展名。

例如：

``` flow
where.exe ocl
git --version
python --version
```

实际能否执行取决于对应程序是否安装、是否位于 `PATH` 中，以及 Windows
对该程序的执行策略和权限设置。

外部程序的参数和行为由被调用程序决定，不属于 OpenCLI
内置命令的功能范围。

\---

## C/C++ 集成接口

公开头文件：

``` cpp
#include <opencli/opencli.h>
```

头文件提供 C ABI，并在 C++ 环境下额外提供 `opencli::Runtime` RAII
包装类。所有跨 ABI 的字符串均为 UTF-8。

### C ABI 核心接口

\---

接口                                作用

\---

`ocl\_version()`                     获取版本字符串

`ocl\_create()` / `ocl\_destroy()`    创建和销毁运行时

`ocl\_set\_output()`                  设置输出回调

`ocl\_set\_color()`                   启用或禁用颜色

`ocl\_set\_width()`                   设置输出宽度

`ocl\_set\_theme()` /                 设置或读取主题
`ocl\_theme\_name()`

`ocl\_execute()`                     执行 Flow 源码

`ocl\_execute\_file()`                执行脚本文件

`ocl\_should\_exit()` /               查询和重置退出状态
`ocl\_exit\_code()` /  
`ocl\_reset\_exit()`

`ocl\_last\_error()`                  获取最近一次运行时级错误说明

`ocl\_get\_cwd()` / `ocl\_set\_cwd()`   查询或设置当前目录

`ocl\_set\_args()`                    设置脚本位置参数

`ocl\_set\_history\_file()`            设置历史记录文件

`ocl\_history\_count()` /             查询历史记录
`ocl\_history\_get()`

`ocl\_history\_add()` /               添加或清空历史
`ocl\_history\_clear()`

`ocl\_complete()`                    获取 Tab 补全候选

`ocl\_prompt()`                      获取带主题颜色的提示符

`ocl\_builtin\_names()`               获取内置命令名列表

## `ocl\_action\_names()`                获取 slash action 名称列表

详细参数和返回值请以 `include/opencli/opencli.h` 中的声明和注释为准。

### C++ 包装类示例

``` cpp
#include <opencli/opencli.h>
#include <iostream>

int main() {
    opencli::Runtime runtime(\[](const std::string\& output) {
        std::cout << output;
    });

    runtime.setColor(false);
    runtime.setWidth(100);

    if (!runtime.setTheme("mono")) {
        std::cerr << "Unknown theme\\n";
        return 1;
    }

    int status = runtime.execute(
        "echo 'Hello from embedded OpenCLI'\\n"
        "pwd\\n"
    );

    if (!runtime.lastError().empty()) {
        std::cerr << runtime.lastError() << '\\n';
    }

    return status;
}
```

此示例展示头文件中的 C++
包装接口用法。要实际编译运行，还必须先构建并链接项目的核心库，并确保运行时能够找到
`opencli\_core.dll`。

### 输出回调

C ABI 的回调定义为：

``` cpp
typedef void (\*ocl\_write\_callback)(
    const char\* data,
    size\_t length,
    void\* user\_data
);
```

回调收到的是 UTF-8 字节片段，`length`
指定有效字节数。调用方不应假设每次回调都以 `'\\0'` 结尾。

### 生命周期与错误处理建议

* 每个 `ocl\_create()` 创建的运行时都应最终调用 `ocl\_destroy()`。
* 不要在销毁运行时后继续使用其返回的内部字符串指针。
* `ocl\_last\_error()`、提示符、历史项和列表等接口返回的内部指针由运行时管理；应按头文件注释理解其有效期。
* 执行命令后检查返回状态。
* `exit` 命令的退出标志和退出码可通过
`ocl\_should\_exit()`、`ocl\_exit\_code()`
查询，并在需要复用运行时时调用 `ocl\_reset\_exit()`。

\---

## 常见使用示例

### 1\. 查看项目目录

``` flow
pwd
ls -al
tree -L 2 .
```

### 2\. 搜索 TODO

``` flow
grep -R "TODO" src
```

注意：当前 `grep` 的帮助签名并未声明 `-R`
选项；递归搜索更稳妥的方式是先用 `find`
获取文件列表，再逐个处理，或使用已安装的外部 `grep`。

### 3\. 查找 C++ 文件

``` flow
find src -name "\*.cpp"
```

### 4\. 统计源文件行数

``` flow
find src -name "\*.cpp"
```

`wc` 可统计输入文本或文件的行、词和字节。若要批量统计，建议先确认 `find`
输出与当前命令参数展开方式，再按实际文件列表执行。

### 5\. 格式化 JSON

``` flow
json config.json
```

或：

``` flow
cat config.json | json
```

### 6\. 渲染 Markdown

``` flow
md README.md
```

### 7\. 检查目录是否存在

``` flow
when test -d build {
    echo "build directory exists"
} else {
    echo "build directory does not exist"
}
```

### 8\. 建立便捷别名

``` flow
alias ll='ls -al'
alias croot='cd ..'
ll
```

\---

## 限制与注意事项

1. **平台限制**：当前源码依赖 Windows API，目标平台为 Windows
10+
2. **不是 CMD/PowerShell 替代语法**：Flow
有自己的词法分析器和解析器，不应假设 CMD 或 PowerShell
的全部语法都可用。
3. **管道是文本管道**：管道连接标准输入/输出，不是对象管道。
4. **内置命令选项以实现为准**：本文列出注册表中公开的用法；个别细节请通过
`help COMMAND` 或源码确认。
5. **外部命令依赖系统环境**：外部程序需要正确安装，并能通过 `PATH` /
`PATHEXT` 找到。
6. **终端颜色依赖宿主**：ANSI 颜色显示效果受终端模拟器支持情况影响。
7. **脚本错误需要检查退出码**：自动化脚本应根据命令退出状态设计
`when`、`\&\&`、`||` 分支。
8. **文件操作不可逆**：`rm`、覆盖重定向、移动和复制都可能修改真实文件系统，运行前应核对目标路径。

\---

## 安全建议

OpenCLI 能够启动外部程序，也提供文件创建、复制、移动和删除能力。因此：

* 不要运行来源不明的 `.ocl` 脚本。
* 不要在不了解内容时复制执行网络上提供的命令。
* 使用 `rm -r` / `rm -rf` 前，先运行 `pwd` 并检查目标路径。
* 对重要文件使用版本控制或备份。
* 对外部程序调用保持警惕，尤其是脚本中包含的可执行文件、批处理文件和命令替换。
* 在生产环境使用前，应先审查源码并在隔离的测试目录验证行为。

