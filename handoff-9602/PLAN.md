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

On 2026-12-06 the user asked to collapse the work into the minimum number of independent commits.
The six parts below are now in two commits; each one was built and tested without the other:

- `BUG: Prevent and repair repeated subject hierarchy items and segments`: parts 1, 3 and 5
  (MRML core, segmentation core, segmentations subject hierarchy plugin; the data cannot get repeated
  entries anymore, and scenes saved with them are repaired at load).
- `BUG: Fix lost or duplicate items after drag-and-drop in tree views`: parts 2, 4 and 6
  (`qMRMLSubjectHierarchyModel`, `qMRMLSceneModel`, drag-and-drop tests; the views do not create
  repeated entries anymore). `fixes #9602`.

The six separate commits are in the local branch `backup-9602-six-commits`.

Parts:


1. `BUG: Ignore repeated IDs when reordering subject hierarchy items and segments`
   - `Libs/MRML/Core/vtkMRMLSubjectHierarchyNode.cxx`: `ReorderItemChildren` uses the first occurrence of
     a repeated child (logs a warning); current children that are not listed go to the end (as the header
     always documented; before they were dropped from the parent's list).
   - `Libs/vtkSegmentationCore/vtkSegmentation.cxx`: `ReorderSegments` rewritten. Ignores repeated and
     unknown IDs, builds the new order and applies it only if different. Also fixes an out-of-bounds
     `std::equal`, a wrong early return for prefix lists, and an invalidated deque iterator.
   - `qSlicerSubjectHierarchySegmentationsPlugin.cxx` (`onSubjectHierarchyItemChildrenReordered`): the
     segment order is updated only if every segment has a subject hierarchy item with its segment ID.
     With an incomplete list `ReorderSegments` would move the listed segments after the others.
   - Tests: `TestReorderSegments` in `vtkSegmentationTest2.cxx`; reorder cases in
     `vtkMRMLSubjectHierarchyNodeTest1.cxx` (this test was never registered with ctest; now it is);
     segment reorder cases in `SegmentationsModuleTest1.py` (`TestSection_SubjectHierarchy`).
2. `BUG: Fix lost or duplicate items after drag-and-drop in subject hierarchy tree`
   All changes are in `qMRMLSubjectHierarchyModel` (the tree view is not changed), and nothing has to be
   done when the drag is finished. This is how Qt's own `QTreeWidget` handles it: the drop itself is the
   move, and the later removal of the source rows is prevented.
   - `dropMimeData` does not call the base class, so no copy of the dragged rows is inserted. It stores
     the dropped items, the new parent and the item they were dropped before (the first item at or
     after the drop row that is not dragged; none = append), and queues `delayedItemChanged`.
   - `delayedItemChanged` runs when the event loop is reached (not inside the platform's drop callback,
     because plugins may show popups or run long operations). It asks the plugins to reparent the items,
     then calls `ReorderItemChildren` once for the new parent. The model is updated from the subject
     hierarchy as after any other change. The stored drop is applied once and then cleared.
   - `removeRows` is overridden and returns false. Views call it when the drag is finished, to remove the
     dragged (selected) rows. Rows are only removed when items are removed from the subject hierarchy;
     the model's own code calls `QStandardItemModel::removeRows` directly.
   - Since the model is never changed by the drop, each item is in the model exactly once at all times,
     and it does not matter when (or if) the platform reports the end of the drag. No timer, no
     `startDrag` override, no dependence on when Qt deletes the drag object or the mime data (on X11 and
     Wayland the platform plugin owns the drag object and deletes it on its own schedule, which is why
     the earlier `finishDragAndDrop` + mime-data-deleted approach was dropped).
   - Items that a plugin adds to the new parent while it handles the drop are placed at the drop
     position and selected (found by comparing the children of the new parent before and after the
     plugin call). This covers a segment moved to another segmentation (the segments plugin copies it,
     so it gets a new item) and segments imported from a labelmap or model dropped into a segmentation
     (the dragged node stays where it was).
   - `updateSubjectHierarchyItemFromItem` (called from `onItemChanged`) no longer writes the parent and
     row position of a model item into the subject hierarchy; it only writes item data (name, etc.).
     Rows are only moved when the model is updated from MRML, so this write-back could only copy a
     row position that was not updated yet. It was a bug in the original code too, hidden during
     drag-and-drop by the drag branch of `onItemChanged`: `SetItemParent(B, C)` with a tree view
     attached moved C to the end of its parent (`ABCD` became `ADC` instead of `ACD`).
   - `dropMimeData` accepts only move drops of the data that `mimeData` of the same model created last
     (so nothing dragged from another model or application is applied), and each drag can be dropped once.
   - `onItemChanged` no longer has a drag-and-drop branch: item edits are always applied immediately.
   - Items are not moved into themselves or their descendants; an item dragged together with its
     ancestor stays under its parent (as Qt did); items or the new parent removed between the drop and
     applying it are skipped.
   - `mimeData()` returns early if the base class returns null (it crashed).
   - Removed: `ItemDragInfo`, `completePendingDragAndDropReverts` (there is nothing to revert in the
     model anymore), `DelayedItemChangedInvoked`, `IsDroppedInside`.
   - Test: `Modules/Loadable/SubjectHierarchy/Testing/Python/SubjectHierarchyDragAndDropTest.py`
     (calls the model as the view does: `mimeData`, `dropMimeData`, then `removeRow` for the dragged
     rows either before or after the event loop applies the drop; the result must be the same and the
     model must match MRML at every step; single and multiple items, same and other folder, drop on the
     parent, item with child, cancelled drag, item edit during a drag, drop on itself or a descendant,
     foreign mime data, items removed after the drop, items moved with the MRML API, segment reorder
     in a segmentation, segments moved to another segmentation, labelmap dropped into a segmentation;
     19 cases).
3. `BUG: Fix cycle when reordering subject hierarchy item children` (bug that existed before)
   - `ReorderItemChildren` skips the parent item and its ancestors (with an error) if they are in the
     list of children; before this created a cycle. Test case in `vtkMRMLSubjectHierarchyNodeTest1.cxx`.

4. `BUG: Fix lost or duplicate nodes after drag-and-drop in scene model`
   The same fix in `Libs/MRML/Widgets/qMRMLSceneModel` (base of the node tree models, for example
   `qMRMLSceneTransformModel`), which used the same pattern with a 200 ms timer.
   - `dropMimeData` does not call the base class. It accepts only move drops of the data that `mimeData`
     of the same model created last, onto a node or the scene item, stores the dropped node IDs and the
     new parent, and queues `delayedItemChanged`.
   - `delayedItemChanged` calls `reparent()` for each dropped node (skips removed nodes, nodes that are
     already under the new parent, nodes dropped into themselves or a descendant, and nodes whose
     ancestor is dropped too), then updates the items of the node from MRML, because by default the
     model does not observe node modifications (`listenNodeModifiedEvent`).
   - `removeRows` is overridden: rows of nodes that are in the scene are not removed (returns false);
     other rows (extra items) are removed as before. The model's own code calls
     `QStandardItemModel::removeRows` directly.
   - `updateNodeFromItem` no longer reparents the node from the position of the model item, and
     `onItemChanged` has no drag-and-drop branch. Removed: the timer, `DraggedNodes`, `DraggedItem`.
   - Test: `Libs/MRML/Widgets/Testing/qMRMLSceneModelDragAndDropTest.cxx` (transform tree; same
     structure as the subject hierarchy test: `mimeData`, `dropMimeData`, `removeRow` before or after
     the drop is applied).
5. `BUG: Use repeated subject hierarchy items and segments once at scene load`
   Scenes saved after the bug happened contain an item (and for segments, the segment in the `.seg.nrrd`
   header) multiple times. They are repaired when they are loaded; a warning is logged for each skipped
   entry, and saving the scene again writes clean files.
   - `vtkMRMLSubjectHierarchyNode::vtkInternal::ResolveUnresolvedItems`: an item is skipped if an item
     with the same ID or for the same data node was resolved already, or (virtual branch items, such as
     segments, which have no data node) the parent already has a child with the same name, owner plugin
     and attributes. Children of a skipped item are resolved against the first item. The first case is a
     scene saved in the session in which the bug happened; the other two are a scene that was loaded
     and saved again (the repeated items got new IDs).
   - `vtkMRMLSegmentationStorageNode`: a segment whose ID was read already is skipped (labelmap, 4D
     labelmap and poly data readers).
   - `vtkSegmentation::AddSegment`: if the ID is already used then the segment still replaces the
     segment with that ID (as before), but the ID is not added to the segment list again (warning).
   - Not handled: a repeated *folder* whose copy has a different ID cannot be told apart from a second
     folder with the same name, so it is kept (its repeated data node items are skipped, so it is empty).
   - Tests: `SubjectHierarchyRepeatedItemsTest.py` (saves a scene, repeats items in `scene.mrml` and a
     segment in the `.seg.nrrd` header, loads it; with the same and with different item IDs),
     `TestAddSegmentWithExistingId` in `vtkSegmentationTest2.cxx`.
6. `ENH: Add subject hierarchy drag-and-drop test with simulated mouse events`
   - `SubjectHierarchyMouseDragAndDropTest.py`: `simulate_real_drag.py` as a unit test with four cases
     (tree view or plain `QTreeView`, drag finished immediately or late). ctest runs it with
     `QT_QPA_PLATFORM=minimal` (set with `set_tests_properties` in the `CMakeLists.txt`); with any other
     platform plugin the cases are skipped.

Decision made by the user: the solution must not depend on timing, and must be simple, stable and the
same on all platforms. Do not reintroduce a timer, and do not rely on when the drag is reported finished.

## Verified so far

On two Windows machines (Qt 5.15.2, Release build); the second one after a full build from scratch and
with all six parts:

- Issue's script (`reorder_duplicate_id_repro.py`): 4 segments at every step (was 5).
- `simulate_real_drag.py` with the `minimal` Qt platform (real `startDrag`/`QDrag::exec` path):

  | Code | drag ends immediately | `SLOW_DRAG_END=1` (macOS-like) |
  |---|---|---|
  | Original | scene `ACBD` (ok) | scene `ABCD`, tree `ACBD` (**bug reproduced**) |
  | Fixed, tree view | `ACBD` | `ACBD` |
  | Fixed, `PLAIN_TREE_VIEW=1` | `ACBD` | `ACBD` |

  When the drag ends immediately the log order is `startDrag returned` (scene and tree still `ABCD`),
  then `drop applied to scene`. With `SLOW_DRAG_END=1` it is `drop applied to scene`, then
  `startDrag returned` (scene and tree `ACBD`). In both cases the model reports row changes only after
  `drop applied to scene`.
  The log contains no `rowsInserted`/`rowsRemoved` at all: the drop does not add or remove rows.
- 21 ctest tests matching
  `SubjectHierarchy|Segmentation|vtkSegmentationTest|vtkMRMLSubjectHierarchyNodeTest1` pass, and so
  do the 42 tests that also match `Hierarchy|Tree|DataModule|SceneModel`.
  On Windows with current `main`, `py_SubjectHierarchyCorePluginsSelfTest` and
  `py_SubjectHierarchyGenericSelfTest` fail at startup unless
  `lib/Slicer-5.13/cli-modules/Release/Convert4DImageTo3DSeries.exe` is moved out of the build tree for
  the test run. This is not related to this branch: BRAINSTools commit `65b72596` (in Slicer since
  PR #9545) builds this utility into the CLI modules folder, and Slicer reports that it cannot load it
  as a CLI module. No issue or PR was open for it on 2026-12-05.
- The new test cases were run without and with each fix: they fail without it and pass with it
  (all 19 cases of `SubjectHierarchyDragAndDropTest.py` fail with the original model, for example
  `'ABCDB' != 'ABCD'` for the rows of the model after a drop; incomplete segment list; cycle in
  `ReorderItemChildren`).
- Parts 4 to 6 (2026-12-05): 209 ctest tests pass that match
  `SubjectHierarchy|Segmentation|vtkSegmentationTest|Hierarchy|Tree|DataModule|SceneModel|^qMRML|vtkMRMLScene|Transform|NodeComboBox|Markups.*Tree|py_.*Scene`
  (CLI module tests excluded), including the new `qMRMLSceneModelDragAndDropTest`,
  `py_nomainwindow_SubjectHierarchyRepeatedItemsTest` and
  `py_nomainwindow_SubjectHierarchyMouseDragAndDropTest` (ctest sets `QT_QPA_PLATFORM=minimal` for it;
  the output shows that all 4 cases ran, none was skipped).
  Without the fix: `qMRMLSceneModelDragAndDropTest` fails with the original scene model (a node is in the
  model twice after the drop); `vtkSegmentationTest2` fails with `Expected: A B C D Actual: A B C D B`;
  both repeated-items cases of `SubjectHierarchyRepeatedItemsTest.py` fail (items listed twice under
  the scene) and its case with an unmodified scene passes.
- Two-commit layout (2026-12-06), each commit without the other, full build each time:
  the widgets commit alone passes 207 tests of the same set (all three drag-and-drop tests, including
  the segment cases); the core commit alone passes 206 tests of the same set (including
  `vtkSegmentationTest2`, `vtkMRMLSubjectHierarchyNodeTest1`, `SegmentationsModuleTest1` and
  `SubjectHierarchyRepeatedItemsTest`).
- Not verified: manual drags with the native platform plugins on macOS and Linux (X11, Wayland). The
  fix no longer contains anything platform-specific, but nobody has dragged by hand there yet.
  `py_nomainwindow_SubjectHierarchyMouseDragAndDropTest` has only been run on Windows: it relies on
  the `minimal` platform plugin being available and on Slicer starting with it on macOS and Linux
  (if the plugin is missing there, Slicer fails to start and the test fails instead of being skipped).

## How to build and test on the new machine

1. Check out the branch and do a **full build** of Slicer (not just one library).
   The headers of `qMRMLSubjectHierarchyModel` and `qMRMLSceneModel` gained a virtual override
   (`removeRows`). On Windows,
   modules that create the class hold their own copy of its vtable, so if they are not rebuilt the
   override may silently never be called. This cost hours once already (with an earlier version).
2. Always set `DASHBOARD_TEST_FROM_CTEST=1` when running Slicer tests or scripts (suppresses the
   vtkDebugLeaks dialog).
3. Run the tests from the Slicer inner build directory:

   ```
   ctest -C Release -R "SubjectHierarchy|Segmentation|vtkSegmentationTest|vtkMRMLSubjectHierarchyNodeTest1|SceneModel" -j4
   ```

4. Simulated real drag (use `Slicer.exe` on Windows; with Git Bash on Windows pass MSBuild options
   with `-m`, not `/m`):

   ```
   QT_QPA_PLATFORM=minimal DASHBOARD_TEST_FROM_CTEST=1 ./Slicer --no-main-window --no-splash \
     --disable-cli-modules --python-script <repo>/handoff-9602/simulate_real_drag.py
   SLOW_DRAG_END=1 QT_QPA_PLATFORM=minimal ... (same command)
   ```

   Last line is `RESULT scene=... tree=... PASS|FAIL`; exit code 0 on pass.
   Add `PLAIN_TREE_VIEW=1` to drag in a plain `QTreeView` on the same model (the fix is only in the
   model, so any view must give the same result).
   If `minimal` is not available, check which platform plugins the Qt install has; `offscreen` does
   **not** work (its drag implementation returns immediately).
5. To see the bug on the original code: `git stash`/revert the changes under
   `Modules/Loadable/SubjectHierarchy/Widgets`, full build, run step 4 with `SLOW_DRAG_END=1`.
6. If the new machine is a Mac: also drag items by hand in the Data module (reorder in a folder, move
   to another folder, reorder segments in a segmentation, drag a markup at scene level), then check
   that each item is listed once and that the order matches after save and reload.

## Remaining work

### A. Code review findings on the two commits

Done (see "What is done"): 4 is folded into commit 1 and 5 is in commit 3. Commit 2 was rewritten, and
the code that findings 1, 2, 3, 7, 9 and 10 were about no longer exists:

- 1 (other views never applied the drop), 2 (view deleted during the drag), 9, 10: there is no
  `startDrag` override or `finishDragAndDrop` anymore; the model handles the drop for any view.
- 3 (item edit during a drag handled as a drop, state not reset after a cancelled drag): `onItemChanged`
  has no drag branch; the only drag state is the list of dragged items, which is used only to recognize
  the model's own mime data in `dropMimeData`.
- 7 (endless loop in `completePendingDragAndDropReverts`): the function is removed.

Notes on the fixes:

- Finding 4: `vtkSegmentationHistory::RestoreState` always passes the complete segment list (it adds or
  removes segments to match the restored state first), so it did not need a change.
- `removeRows` of the model now always returns false. Nothing in Slicer core called it from outside the
  model, but an extension that removed rows of this model directly (instead of removing the item from
  the subject hierarchy) would be affected.
- The public methods `reparent()` and `moveToRow()` of the model are kept, but the model does not call
  them anymore.

Left for separate issues (the user files them):

6. Items moved to a new parent through `ReorderItemChildren` do not trigger the normal reparenting
   events.
8. If a plugin rejects a reorder within the same folder, the reorder is still applied to MRML
   (`qMRMLSubjectHierarchyModel::delayedItemChanged`). The rewritten function keeps this on purpose
   (the `else if (oldParentShItemID != newParentShItemID)` branch); removing that condition fixes it.

Found while working on these, not changed:

- The header documentation of `vtkSegmentation::ReorderSegments` says the segments are "inserted after
  the specified segment"; they are inserted before it.

### B. Other open items

Done on 2026-12-05, after the user approved them (parts 4 to 6 in "What is done"): the same fix in
`qMRMLSceneModel`, repair of scenes saved with a repeated entry, the simulation as a ctest.

Still open:

- Push and PR. Parts 1 to 3 (as three commits) and the handoff commit were force-pushed to the fork
  (`lassoan`) on 2026-12-05 with the user's approval (`bf7a385e89` -> `716eb80331`, kept in the local
  branch `backup-9602-pushed-716eb80331`). The two-commit layout is local only; pushing it is another
  force-push. Ask the user before pushing and before opening a PR. The state before the rework is in the local branch
  `backup-9602-before-rework`; the `startDrag`/`finishDragAndDrop` version is in the local branch
  `backup-9602-finish-drag-version`.
- `removeRows` of `qMRMLSceneModel` now refuses to remove rows of nodes that are in the scene. As for
  the subject hierarchy model, an extension that removed such rows directly would be affected.
- Closed surface segmentation files (`.vtm`) with a repeated segment are handled by the same check in
  the reader, but there is no test for them.
- The BRAINSTools startup failure (see "Verified so far") is only reported in a comment on Slicer
  PR #9545 (https://github.com/Slicer/Slicer/pull/9545#issuecomment-7240200572, 2026-11-28); no reply,
  no issue and no fix in Slicer or BRAINSTools `main`, nothing on Discourse. Nothing was posted from
  this work.

## Conventions for this user and repository

- Commit messages use Slicer prefixes (`BUG:`, `ENH:`, `COMP:`, `STYLE:`), and **no**
  `Co-Authored-By` or other attribution trailers.
- Fold further fixes into the matching commit (commit 1: MRML and segmentation core, segmentations
  plugin; commit 2: widgets and drag-and-drop tests). Keep the two commits independent: each must
  build and pass its tests without the other.
- Do not add the unrelated untracked files in the repository root to any commit.

## Files in this folder

- `PLAN.md`: this file.
- `simulate_real_drag.py`: drives a real drag through Qt's drag loop with synthetic mouse events;
  reproduces the bug on the original code with `SLOW_DRAG_END=1`. `PLAIN_TREE_VIEW=1` uses a plain
  `QTreeView` instead of `qMRMLSubjectHierarchyTreeView`.
- `reorder_duplicate_id_repro.py`: the reproduction script from the issue (repeated ID passed to
  `ReorderItemChildren`).
