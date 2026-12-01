# IMPL — page_word.c smoothness (cached label writes + enrich reuse)

Worktree: `.agents/worktrees/perf/ui-smoothness`
Scope: **only** `components/ui_pages/src/page_word.c` (plus this note). No build, no flash.
Input: `perf_notes/todo_word.md` §3 + §5, AGENT.md §9.0.1.1 (rules 1+2) and §9.0.8 ⑥.

## 1. What changed

### 1.1 One cached-write helper for every label on the page

Added `label_set_cached(label, text)`:

```c
const char *current = lv_label_get_text(label);
if (current != NULL && strcmp(current, text) == 0) return;
lv_label_set_text(label, text);
```

Every `lv_label_set_text*` on this page now goes through it: the card body, the
hint line, the enrichment footnote, the 今日易忘 button caption, the progress
line and both stats formats.

Why this is worth doing at all — confirmed in the LVGL source we ship, not
assumed:

- `lv_label_set_text()` → `set_text_internal()` **frees the old text buffer and
  mallocs a new one**, then `lv_label_mark_need_refr_text()`
  (`managed_components/lvgl__lvgl/src/widgets/label/lv_label.c:981`).
- `lv_label_set_text_fmt()` → `lv_label_set_text_vfmt()` does the same and
  formats into a **freshly measured heap buffer**
  (`lv_label.c:146`, `lv_text_set_text_vfmt`).
- Neither compares first, so an identical write costs
  `free + malloc + format + invalidate`, and the next refresh re-wraps the text.

The card label is the expensive one: spelling + 释义 + 例句 (up to 580 B),
`LV_LABEL_LONG_MODE_WRAP`, TITLE font, CJK. Before this change the *same* card
was re-wrapped up to three times in a row (`on_show`, reveal/grade, then again
from `enrich_ready_async()` when the worker finished even though it had changed
nothing).

`lv_obj_add_flag()` / `lv_obj_remove_flag()` needed no such guard: both already
early-out on an unchanged flag (`lv_obj.c:256`, `:295`). Verified, so no flag
cache was added (that is why only the text writes appear in the diff).

### 1.2 The card body is formatted into one PSRAM scratch buffer

`render_card()` used `lv_label_set_text_fmt()`. To compare before writing, the
text has to be built first, so it is formatted into
`static EXT_RAM_BSS_ATTR char s_card_text[WORD_SPELLING_MAX + WORD_MEANING_MAX +
WORD_EXAMPLE_MAX + 8]` (584 B, PSRAM) and passed to the helper.

- Sized from the field maxima, so the formats cannot truncate
  (worst case 577 B + NUL).
- **In PSRAM, not on the stack**, and **not** a static copy of each label's text:
  the LVGL task stack is internal RAM (§9.0.8 ⑥ is about exactly that), and a
  static text cache would go stale when the content block is destroyed and
  rebuilt on every page switch (`content_destroy()` / `content_create()`).
  Comparing against the label's own text is always in sync — a rebuilt label
  holds `"Text"`/`""`, never the previous card's string — and costs no internal
  BSS.
- One shared buffer is safe because every `render_*` here runs on the LVGL task
  (page hooks, widget callbacks, `lv_async_call`) — AGENT.md §9.0.1.1 rule 1.

This is the one deliberate difference from the `label_set_cached()` in
`page_settings.c:742` (which copies each string into its own static cache);
that page's labels are never destroyed, this page's are.

### 1.3 Progress line only rewrites when the numbers change

`render_progress()` builds the 易忘 caption (32 B), the progress line (96 B) and
the stats line (160 B) into small **stack** buffers and passes them through the
helper, so:

- the second `render_progress()` of one grade tap (the first runs from
  `next_word()`, the second from the `WORD_EVENT_*` that `word_review()` posts,
  via `word_on_event`) is now pure `strcmp` — no label is rewritten;
- every `on_show` no longer rewrites 易忘 / `N/M · 等级 L` / stats when the
  numbers are unchanged (they come from RAM caches, so they usually are);
- `maimemo_sync_done_event` / `_failed_event` no longer repaint identical text.

### 1.4 Enrichment: no second 5 KB worker for a result already in hand

`enrich_start()` used to `memset(&s_enrich, 0, …)` unconditionally, so returning
to a card already enriched in this session — queue wrap-around, or 重新开始 —
threw the result away and started **another** 5 KB `th_mm_enrich` task for it
(and, for a cloud-only card, re-wrote the content it had already fetched).

Now the spelling the cache belongs to is remembered in
`static EXT_RAM_BSS_ATTR char s_enrich_spelling[WORD_SPELLING_MAX]` (PSRAM):

- request for the **same** spelling **and** `s_enrich_valid`: no worker;
  `enrich_apply_to_card()` puts the 释义/例句 back into `s_word` (which
  `word_next()` overwrote with the queue's content-less copy) and returns.
  Nothing needs repainting: `next_word()` has just rendered the front of the
  card, and `render_enrich()` restores the footnote on reveal.
- same spelling but the earlier fetch **failed** (`s_enrich_valid == false`):
  falls through to a new worker, i.e. retries as before.
- different spelling, no word, no token, or a worker already in flight:
  unchanged behaviour (`s_enrich_pending` still prevents duplicates).

The fill logic moved into `enrich_apply_to_card()`, shared by the worker and the
cached path — same two `strlcpy`s, same "only fill empty fields" rule, same log.

**Not** changed, deliberately (per the brief and §9.0.8 ⑥): the worker is still
one-shot, still `xTaskCreate(..., "th_mm_enrich", 5120, …)`, still freed by
`vTaskDelete(NULL)`. Making it persistent would trade ~5 KB of *retained*
internal RAM for CPU, and RAM is the tighter resource here.

Also unchanged: the flip. `card_clicked_cb` is byte-identical — reveal is still
an instant text swap, no animation added.

## 2. Expected gain

Cannot be measured on device from this worktree (no build/flash allowed), so
these are structural numbers, not timings:

- **Per avoided write:** one `free` + one `malloc` of the label text (the whole
  string, up to 580 B for the card) + one `lv_label_mark_need_refr_text` +
  one text re-wrap on the next refresh, including the glyph-layout pass for
  every CJK glyph on the card. The card is the single largest text object of the
  page, so this is the biggest of the three labels.
- **Grade tap:** 1 of 3 label writes removed (progress line, second pass via the
  word event); the reveal/grade labels genuinely change and are still written.
- **Enrich worker finishing (`enrich_ready_async` → `render_card`):** when the
  worker contributed nothing (local-book card, no 助记), the card + hint +
  footnote rewrite disappears entirely — this is the "3 full re-measures for one
  line" case from the audit.
- **Page entry (`on_show`):** progress / stats / 易忘 writes disappear when the
  numbers are unchanged (usual case) — one full re-layout of three labels saved
  per page switch.
- **Revisited card:** one whole `th_mm_enrich` task (5 KB internal stack,
  internal heap) not created; that is the allocation §9.0.8 ⑥ calls the board's
  tightest point. Only happens on wrap-around / 重新开始 / repeated visit of the
  same word inside one session, so treat it as a tail-risk reduction rather than
  a throughput win.

If the lead wants numbers: `bash tools/dsh.sh bench <label text>` measures one
label write + synchronous redraw, and `bench-screen` the per-frame cost; a
before/after grade tap could be timed with a temporary `SYS_LOGI` around
`render_card`/`render_progress` in both builds.

## 3. Verification done here

- `git diff` reviewed: one file, no unrelated refactor, no new allocation in any
  callback (heap churn strictly decreases).
- **Syntax/warning check with the project's real flags** (`compile_commands.json`
  from `build/`, which carries `-Wall -Werror -Wextra -Wno-error=extra,
  -std=gnu23` and the `@build/toolchain/cflags` response file with the picolibc
  specs): `riscv32-esp-elf-gcc -fsyntax-only components/ui_pages/src/page_word.c`
  → **exit 0**, and the unmodified `HEAD` snapshot with the same command → also
  exit 0, so the checker itself is sound. This is a single-translation-unit
  syntax check, **not** an `idf.py build`; the lead still owns the real build.
  (The check needs `-specs=build/specs/picolibc.specs` via the response file —
  without it every `#include <stdio.h>` in the tree fails, which is why the
  naive compile line is misleading.)

## 4. Residual risk

1. **Shared scratch buffer.** `s_card_text` is safe only while `render_card()` /
   `render_enrich()` stay on the LVGL task. Calling `render_card()` from the
   enrich worker (or any other task) would corrupt it. The comment on the
   declaration says so; nothing in the current code does it.
2. **Fixed-size stats/progress buffers (32/96/160 B).** Generous against the
   current formats (worst case ≈ 17/55/~100 B), but a future format change that
   lengthens a line would truncate silently instead of LVGL growing the buffer
   automatically. The card buffer is derived from the field maxima, so it cannot
   truncate.
3. **Enrich cache is keyed by exact spelling** (`strcmp`, not `strcasecmp`) and
   only when the previous fetch succeeded. A near miss just starts a worker —
   old behaviour. If the same spelling can ever appear with different card
   content, the cached 释义/例句 is re-applied only to *empty* fields, so a
   curated local card is never overwritten.
4. **Revisiting a card no longer re-fetches its enrichment** when the previous
   result was valid. That is the intent; a *failed* fetch still retries.
5. **Pre-existing race, not fixed (out of scope).** `enrich_worker` writes
   `s_enrich` / `s_enrich_valid` / `s_word.meaning|example` from its own task,
   and only the final repaint is marshalled through `lv_async_call`. If the user
   advances while a fetch is in flight, the result is still applied to whatever
   `s_word` holds by then (and the follow-up `render_card()` repaints it). The
   spelling cache is cleared on every card change, so it cannot *serve* that
   stale result under the wrong word, but the existing attribution bug remains.
   A proper fix is a generation counter checked in `enrich_ready_async()` —
   recommended as a separate change.
6. **No `render_card` skip for `enrich_ready_async` itself.** The async call
   still runs `render_card()`; it is now cheap (a few `strcmp`), but it still
   walks the render path. Deleting the call when the worker changed nothing
   would need the worker to publish "nothing changed" — more shared state than
   the guard is worth.
7. `render_progress()` still calls `word_queue_position()` /
   `word_cloud_weak()` / `maimemo_get_cached_progress()` on every invocation
   (locked PSRAM reads, documented as I/O-free). Those are inputs to the cached
   text and were left alone; caching *those* would add a stale-data class of bug.
