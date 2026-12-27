#pragma once

#include "builtins.hpp"

#include <string>
#include <string_view>

namespace ocl::bi {

void err(Invocation& inv, std::string_view message);
void line(Invocation& inv, std::string_view text);
bool parseInt(std::string_view s, long long& out);
std::string quoteDisplay(std::string_view s);

int cmd_alias(Invocation&);
int cmd_unalias(Invocation&);
int cmd_set(Invocation&);
int cmd_unset(Invocation&);
int cmd_export(Invocation&);
int cmd_env(Invocation&);
int cmd_exit(Invocation&);
int cmd_history(Invocation&);
int cmd_theme(Invocation&);
int cmd_clear(Invocation&);
int cmd_help(Invocation&);
int cmd_version(Invocation&);
int cmd_break(Invocation&);
int cmd_continue(Invocation&);

int cmd_pwd(Invocation&);
int cmd_cd(Invocation&);
int cmd_ls(Invocation&);
int cmd_tree(Invocation&);
int cmd_mkdir(Invocation&);
int cmd_rmdir(Invocation&);
int cmd_rm(Invocation&);
int cmd_cp(Invocation&);
int cmd_mv(Invocation&);
int cmd_touch(Invocation&);
int cmd_stat(Invocation&);

int cmd_md(Invocation&);
int cmd_json(Invocation&);

int cmd_echo(Invocation&);
int cmd_cat(Invocation&);
int cmd_head(Invocation&);
int cmd_tail(Invocation&);
int cmd_wc(Invocation&);
int cmd_grep(Invocation&);
int cmd_sort(Invocation&);
int cmd_uniq(Invocation&);
int cmd_cut(Invocation&);
int cmd_tr(Invocation&);
int cmd_find(Invocation&);
int cmd_test(Invocation&);
int cmd_true(Invocation&);
int cmd_false(Invocation&);
int cmd_which(Invocation&);
int cmd_basename(Invocation&);
int cmd_dirname(Invocation&);
int cmd_realpath(Invocation&);

} // namespace ocl::bi
