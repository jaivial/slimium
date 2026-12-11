/* QA, observability, persistent grants/injects, virtual tab suspension,
 * named contexts, session save/load, diagnostics, handoff, and SEO helpers. */
#ifndef SLIM_QA_H
#define SLIM_QA_H
#include "cmd.h"

/* Compact in-page console + fetch/XHR ring buffer script (installed via
 * Page.addScriptToEvaluateOnNewDocument by the keeper and lazily by console/net).
 * Stored under Symbol.for("slimium.console") (and aliased to Symbol.for("cu.console")). */
extern const char SLIM_CONSOLE_JS[];

/* Ensure SLIM_CONSOLE_JS is installed in the current page (idempotent). */
int qa_ensure_console(ctx_t *c);

/* Read console entries from the page ring buffer with cu-compatible filters.
 * Returns 0 on success (writes to c->oj and c->ot), -1 on error. */
int qa_console_read(ctx_t *c, const char *level, const char *grep, long limit, long since, int clear_buf);

/* Named browser context mapping (<session>.contexts.json).
 * Resolves a human context name to a CDP browserContextId, creating one if create!=0. */
int qa_context_resolve(ctx_t *c, const char *name, int create, char **out_id);
int qa_context_forget(ctx_t *c, const char *name_or_id);

/* Virtual tab suspension (<udd>/.slimium-suspended):
 * Format per line: <vid> <ctx_id_or_-> <sx> <sy> <url>\t<title>\n
 * Allows closing idle Chromium targets while keeping transparent tab handles that
 * wake cleanly on next access. */
int qa_suspend_tab(ctx_t *c, const char *tid, char **out_url);
int qa_wake_if_suspended(ctx_t *c, const char *id_or_prefix, char **out_real_tid);
int qa_suspended_list(ctx_t *c, sbuf *json_out, sbuf *text_out, int *count);

/* Marks overlay helpers for `shot --marks` and `shot --annotate`. */
int qa_overlay_marks(ctx_t *c, const char *tid);
int qa_overlay_annotate(ctx_t *c, const char *spec);
void qa_overlay_clear(ctx_t *c);

/* Glob matcher (* and ?) used by `inject`. */
int qa_glob_match(const char *pat, const char *str);

/* Module registration hook (called from src/cmd_modules.c). */
const cmd_def *slim_qa_commands(size_t *count);

#endif
