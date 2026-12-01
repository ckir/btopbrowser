# Browser process grouping ("browser support") — design

Date: 2026-12-01 · Status: approved to proceed (user delegated judgment, waived agy consult)

## Intent

btop's flat process list shows every browser child process (renderers, GPU
processes, utility processes) as its own row, so one browser can occupy dozens
of rows with no indication of what the browser costs as a whole. Tree view can
collapse them, but the default view is flat.

This adds browser awareness to the flat list: all processes belonging to one
browser instance collapse into a single aggregated row that shows total CPU,
memory and thread count, with the number of hidden processes shown in the row.

## Goals

- One row per browser instance in the **flat** process list, carrying summed
  `cpu_p`, `cpu_c`, `mem`, `threads`.
- Configurable: on/off flag plus a configurable list of browser name fragments.
- Correct row counts (`numpids`) and correct interaction with the user filter,
  sorting (aggregated rows must sort by their aggregate) and pausing.
- Unit tests over synthetic `proc_info` vectors.

## Non-goals / anti-goals

- No change to tree view (it already groups children under their parent; the
  existing `proc_aggregate` / `proc_tree_auto_collapse` options cover it).
- No network attribution, no per-browser detail box redesign, no web UI.
- No new dependencies.

## Design

### Config keys (registered in `src/btop_config.cpp`)

| key | type | default | meaning |
|---|---|---|---|
| `proc_browser_group` | bool | `true` | Collapse browser processes into one row in non-tree view |
| `proc_browser_group_names` | string | `chrome chromium brave vivaldi opera msedge microsoft-edge firefox librewolf waterfox falkon qutebrowser epiphany midori` | Space-separated case-insensitive fragments identifying browsers |

Registered in all four places that matter: `descriptions` (also drives config
file load validation via `valid_names` and `current_config()` output), `bools`,
`strings`, plus an options-menu help entry in `src/btop_menu.cpp` and the
README config sample.

### Detection

A process is a browser if its lowercased `name`, or the lowercased basename of
its `cmd` (text up to the first space, after the last `/`), contains any
configured fragment. Matching on `cmd` as well as `name` is required because
browsers rename child processes (Firefox content processes report comm
`Web Content` with cmdline `/usr/lib/firefox/firefox --contentproc ...`).

Each matched process records the **first matching fragment index** ("family").
Walking up the parent chain to find the group leader stops when the parent's
family differs, so a Firefox launched from Chromium is not absorbed into the
Chromium group.

### Grouping — `Proc::group_browser_procs(vector<proc_info>&, bool no_update, bool tree_mode) -> int`

Shared, in `src/btop_shared.cpp`, called from every OS `Proc::collect()`
between the filter block and `proc_sorter`, returning the number of rows it
hides. Order matters:

1. **Undo previous grouping** — for every proc flagged `grouped`: restore
   `filtered = false`, clear the flag; clear every `grouped_count`. This makes
   the function idempotent and lets `filter_found` (owned by the user filter)
   stay untouched: `grouped` records only flips *we* made.
2. If `tree_mode`, `proc_browser_group` is off, or the fragment list is empty →
   return 0 (step 1 already cleaned up).
3. Build `pid → index` map; compute each proc's family.
4. Leader = topmost ancestor with the same family (bounded walk).
5. Groups with ≥2 members: sum `cpu_p`/`cpu_c`/`mem`/`threads` of members whose
   `state != 'X'` into the leader (skipped when `no_update`, because on update
   cycles collection has already rewritten every proc's own values from
   `/proc`, and on paused cycles the values must not be summed twice), set
   `grouped_count`, and hide non-leader members with `filtered = true` +
   `grouped = true`. Members already hidden by the user filter are not counted
   in the returned value (they are already counted in `filter_found`).

Call site per backend (Linux shown, all five identical in shape):

```cpp
//* Sort processes
if ((sorted_change or tree_mode_change) or (not no_update and not pause_proc_list)) {
    proc_sorter(current_procs, sorting, reverse, tree);
}
```
becomes
```cpp
const int browser_grouped = group_browser_procs(current_procs, no_update, tree);
//* Sort processes
if (...) { proc_sorter(...); }
...
numpids = (int)current_procs.size() - filter_found - browser_grouped;
```

Running **before** `proc_sorter` means aggregated rows sort by their
aggregated CPU/memory instead of the leader's own idle usage. Running after
the filter block means `filtered` at undo time is exactly the user filter's
state.

### Display (`src/btop_draw.cpp`, flat view only)

The name column shows `name (+N)` when `grouped_count > 0`, only if the suffix
fits inside `prog_size` (otherwise the plain name is shown). No other column
changes.

### `proc_info` additions (`src/btop_shared.hpp`)

```cpp
bool grouped{};          // hidden by browser grouping, not by the user filter
size_t grouped_count{};  // other processes aggregated into this one (0 = none)
```

## Known limitations (accepted for v1)

- The detailed info box for a grouped leader reads its values at collection
  time, before aggregation, so it can show the leader's own usage instead of
  the aggregate.
- Following a hidden group member stops following (same as a user-filtered
  process).
- Summed CPU can exceed the per-process clamp (`100 * coreCount`) exactly as
  tree-view `proc_aggregate` already can; the draw code handles large values.

## Test plan — `tests/browser_group.cpp` (gtest, added to `tests/CMakeLists.txt`)

Detection (name, cmd basename, non-browser untouched), leader selection,
cross-family non-merge, value aggregation, `state == 'X'` exclusion, `no_update`
no-double-sum, idempotence across calls, user-filtered member not
double-counted, config-off and tree-mode cleanup of prior marks, config
registration pinned via `Config::current_config()`.
