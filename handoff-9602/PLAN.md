# Handoff: Slicer issue #9602 (drag-and-drop lists an item twice)

Issue: https://github.com/Slicer/Slicer/issues/9602
Branch: `fix-sh-drag-and-drop-duplicate-items` (based on `main` at `1920e117d6`)

This folder is a temporary handoff. **Drop the commit that adds `handoff-9602/` before opening a PR.**

## What the bug is

Dragging an item in the Data module (subject hierarchy tree) could leave the item listed twice, lose the
move, or hide rows. Reported on macOS; intermittent. Related: #9130.

Cause, in order of events:

1. `qMRMLSubjectHierarchyModel::mimeData` records the dragged item IDs.
2. On drop, Qt (`QStandardItemModel::dropMimeData`) inserts a *copy* of the row at the drop position.
   The original row is still in the model.
3. Each inserted cell triggers `onItemChanged`. The original code started a 50 ms timer for
   `delayedItemChanged`, which reads the row order from the model and sends it to MRML
   (`vtkMRMLSubjectHierarchyNode::ReorderItemChildren`; for segments the segmentations plugin forwards
   the order to `vtkSegmentation::ReorderSegments`).
4. Qt removes the original row only when `QDrag::exec()` returns (in `QAbstractItemView::startDrag`,
   via `clearOrRemove()`, which removes the *currently selected* rows).

If step 4 happens after the timer (slow/asynchronous end of the drag session, as on macOS), the item is
in the model twice when the order is read. The repeated ID went into MRML unchecked, was saved with the
scene, and deleting the extra row deleted the node or segment.

## What is done (2 commits)

1. `BUG: Ignore repeated IDs when reordering subject hierarchy items and segments`
   - `Libs/MRML/Core/vtkMRMLSubjectHierarchyNode.cxx`: `ReorderItemChildren` uses the first occurrence of
     a repeated child (logs a warning); current children that are not listed go to the end (as the header
     always documented; before they were dropped from the parent's list).
   - `Libs/vtkSegmentationCore/vtkSegmentation.cxx`: `ReorderSegments` rewritten. Ignores repeated and
     unknown IDs, builds the new order and applies it only if different. Also fixes an out-of-bounds
     `std::equal`, a wrong early return for prefix lists, and an invalidated deque iterator.
   - Tests: `TestReorderSegments` in `vtkSegmentationTest2.cxx`; reorder cases in
     `vtkMRMLSubjectHierarchyNodeTest1.cxx` (this test was never registered with ctest; now it is).
2. `BUG: Fix lost or duplicate items after drag-and-drop in subject hierarchy tree`
   - `qMRMLSubjectHierarchyTreeView::startDrag` override: calls `QTreeView::startDrag`, and when that
     returns (drag fully finished, source rows removed) calls the new
     `qMRMLSubjectHierarchyModel::finishDragAndDrop()`.
   - The 50 ms timer is removed. `onItemChanged` only sets `DropPending` during a drag.
   - Drag state is reset also when a drag is cancelled.
   - `mimeData()` returns early if the base class returns null (it crashed).
   - Test: `Modules/Loadable/SubjectHierarchy/Testing/Python/SubjectHierarchyDragAndDropTest.py`
     (calls the model in the same order Qt does; checks MRML is not modified before the drag finishes).

Decision made by the user: the solution must not depend on timing. Apply the drop only after the drag
is fully processed. Do not reintroduce a timer as the primary mechanism.

## Verified so far (Windows, Qt 5.15.2, Release build)

- Issue's script (`reorder_duplicate_id_repro.py`): 4 segments at every step (was 5).
- `simulate_real_drag.py` with the `minimal` Qt platform (real `startDrag`/`QDrag::exec` path):

  | Code | drag ends immediately | `SLOW_DRAG_END=1` (macOS-like) |
  |---|---|---|
  | Original | scene `ACBD` (ok) | scene `ABCD`, tree `ACBD` (**bug reproduced**) |
  | Fixed | `ACBD` | `ACBD` |

- 21 ctest tests matching
  `SubjectHierarchy|Segmentation|vtkSegmentationTest|vtkMRMLSubjectHierarchyNodeTest1` pass.
- Not verified: a manual drag on macOS with the native platform plugin.

## How to build and test on the new machine

1. Check out the branch and do a **full build** of Slicer (not just one library).
   The header of `qMRMLSubjectHierarchyTreeView` gained a virtual override. On Windows, modules that
   create the view (Data module, PythonQt wrapper) hold their own copy of the class's vtable, so if
   they are not rebuilt the override is silently never called. This cost hours once already.
2. Always set `DASHBOARD_TEST_FROM_CTEST=1` when running Slicer tests or scripts (suppresses the
   vtkDebugLeaks dialog).
3. Run the tests from the Slicer inner build directory:

   ```
   ctest -C Release -R "SubjectHierarchy|Segmentation|vtkSegmentationTest|vtkMRMLSubjectHierarchyNodeTest1" -j4
   ```

4. Simulated real drag (use `Slicer.exe` on Windows; with Git Bash on Windows pass MSBuild options
   with `-m`, not `/m`):

   ```
   QT_QPA_PLATFORM=minimal DASHBOARD_TEST_FROM_CTEST=1 ./Slicer --no-main-window --no-splash \
     --disable-cli-modules --python-script <repo>/handoff-9602/simulate_real_drag.py
   SLOW_DRAG_END=1 QT_QPA_PLATFORM=minimal ... (same command)
   ```

   Last line is `RESULT scene=... tree=... PASS|FAIL`; exit code 0 on pass.
   If `minimal` is not available, check which platform plugins the Qt install has; `offscreen` does
   **not** work (its drag implementation returns immediately).
5. To see the bug on the original code: `git stash`/revert the changes under
   `Modules/Loadable/SubjectHierarchy/Widgets`, full build, run step 4 with `SLOW_DRAG_END=1`.
6. If the new machine is a Mac: also drag items by hand in the Data module (reorder in a folder, move
   to another folder, reorder segments in a segmentation, drag a markup at scene level), then check
   that each item is listed once and that the order matches after save and reload.

## Remaining work

### A. Code review findings on the two commits (not addressed yet)

Introduced by the commits; fix before the PR:

1. **Views other than `qMRMLSubjectHierarchyTreeView` lose drag-and-drop**
   (`qMRMLSubjectHierarchyModel.cxx`, `onItemChanged`). The model relies on the view calling
   `finishDragAndDrop()`. Another view using this model would never apply a drop, and later edits
   would be swallowed because `DraggedSubjectHierarchyItems` stays non-empty. Nothing in Slicer core
   does this (the tree view is the only place the model is created), but extensions could.
   Plan: add a fallback in the model that the tree view pre-empts (must not bring back the race for
   the tree view), or at least reset the state safely.
2. **Possible use-after-free in `startDrag`** (`qMRMLSubjectHierarchyTreeView.cxx`). The view's
   d-pointer and model are used after the nested drag event loop. If the view is deleted during the
   drag, this crashes. Plan: hold a `QPointer` to `this` before `Superclass::startDrag` and return if
   it is null afterwards.
3. **Cancelled drag can still run the reparent logic** (`finishDragAndDrop`). `DropPending` is set by
   any `onItemChanged` during a drag, not only by a real drop. A script editing an item mid-drag, then
   Esc, makes plugins get reparent calls for items never dropped, and the edit is lost.
   Plan: require an actual drop (`IsDroppedInside`, set in `dropMimeData`) before calling
   `delayedItemChanged`; apply non-drop edits normally.
4. **`ReorderSegments` behavior change for partial lists** (`vtkSegmentation.cxx`). A list matching the
   beginning of the current order used to be a no-op; now those segments move to the end (matches the
   header documentation, done on purpose). Risk: `qSlicerSubjectHierarchySegmentationsPlugin.cxx`
   (`onSubjectHierarchyItemChildrenReordered`, ~line 1040) may pass a partial list if some segment
   items do not have the segment ID attribute yet: `{A,B}` on `A,B,C,D` would give `C,D,A,B`.
   Plan: check whether a partial list is possible there (and in `vtkSegmentationHistory.cxx` ~line 274);
   if so, skip the reorder in the plugin when the list is incomplete.

Pre-existing bugs in the same functions (separate commit; 5 and 7 are short):

5. `ReorderItemChildren` can create a cycle if the list contains the parent itself or one of its
   ancestors. Plan: skip such items with an error.
6. Items moved to a new parent through `ReorderItemChildren` do not trigger the normal reparenting
   events. Leave for a separate issue.
7. `qMRMLSubjectHierarchyModelPrivate::completePendingDragAndDropReverts` can loop forever: the
   "scene is not set yet" branch does `continue` without advancing the iterator
   (`qMRMLSubjectHierarchyModel.cxx` ~line 280). Plan: advance the iterator.
8. If a plugin rejects a reorder within the same folder, the reorder is still applied to MRML.
   Leave for a separate issue.

Minor:

9. The duplicate check in `delayedItemChanged` uses `vtkIdList::IsId` (quadratic). Use a set.
10. `SubjectHierarchyDragAndDropTest.py` leaks the `QMimeData` objects (call `deleteLater()`), and has
    no multi-item drag case. Add one.

### B. Other open items

- Scenes already saved with a repeated entry are not repaired on load. Offered to the user, no answer
  yet. Recovery steps are in the issue text.
- `Libs/MRML/Widgets/qMRMLSceneModel.cxx` uses the same pattern with a 200 ms timer
  (`delayedItemChanged`). Offered to fix the same way in a separate commit; no answer yet.
- Optionally turn `simulate_real_drag.py` into a ctest that sets `QT_QPA_PLATFORM=minimal`. Offered,
  no answer yet.
- Push the branch and open a PR. The user has not asked for this yet; ask first.

## Conventions for this user and repository

- Commit messages use Slicer prefixes (`BUG:`, `ENH:`, `COMP:`, `STYLE:`), and **no**
  `Co-Authored-By` or other attribution trailers.
- Fold further fixes into the matching commit where that keeps history clean (commit 1: MRML and
  segmentation core; commit 2: widgets). Pre-existing bugs go into their own commit.
- Do not add the unrelated untracked files in the repository root to any commit.

## Files in this folder

- `PLAN.md`: this file.
- `simulate_real_drag.py`: drives a real drag through Qt's drag loop with synthetic mouse events;
  reproduces the bug on the original code with `SLOW_DRAG_END=1`.
- `reorder_duplicate_id_repro.py`: the reproduction script from the issue (repeated ID passed to
  `ReorderItemChildren`).
