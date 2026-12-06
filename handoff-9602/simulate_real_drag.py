"""Simulate a real mouse drag-and-drop in qMRMLSubjectHierarchyTreeView (Slicer issue #9602).

Synthetic mouse events drive Qt's own drag loop (QAbstractItemView::startDrag -> QDrag::exec -> drop ->
removal of the source row), so the whole drag-and-drop path of the view and the model is exercised.

This only works with a Qt platform plugin that uses Qt's in-process drag loop (QSimpleDrag), such as
"minimal". With the native Windows/macOS platform plugins the OS drag loop reads the physical mouse.

Run (from the Slicer build directory; use Slicer.exe on Windows):

  QT_QPA_PLATFORM=minimal DASHBOARD_TEST_FROM_CTEST=1 ./Slicer --no-main-window --no-splash \
    --disable-cli-modules --python-script <path>/simulate_real_drag.py

Set SLOW_DRAG_END=1 to keep the drag session open for 200 ms after the drop, before the view asks the
model to remove the source row. This imitates macOS, where the drag session ends asynchronously, and it
is what triggers the bug in the original code (drop applied by a 50 ms timer while the dragged item is in
the model twice). With the fix the drop is applied to the scene while the drag session is still open in
this mode, and after the drag session is closed otherwise; the result must be the same.

Set PLAIN_TREE_VIEW=1 to drag in a plain QTreeView that shows the model of a qMRMLSubjectHierarchyTreeView.
The fix is only in the model (the view is not involved), so it must work the same way in any view.

The log must not contain rowsInserted or rowsRemoved before "drop applied to scene": the model is only
changed when it is updated from the scene.

Expected output (item B dragged below C in folder P that contains A, B, C, D):
  RESULT scene=ACBD tree=ACBD PASS
Original code with SLOW_DRAG_END=1:
  RESULT scene=ABCD tree=ACBD FAIL
"""

import os
import time

import qt
import vtk

import slicer

slowDragEnd = bool(os.environ.get("SLOW_DRAG_END"))
plainTreeView = bool(os.environ.get("PLAIN_TREE_VIEW"))


def wait(ms):
    start = time.time()
    while time.time() - start < ms / 1000.0:
        slicer.app.processEvents()
        time.sleep(0.01)


slicer.mrmlScene.Clear(0)
shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
folderP = shNode.CreateFolderItem(shNode.GetSceneItemID(), "P")
items = {name: shNode.CreateFolderItem(folderP, name) for name in "ABCD"}

shTreeView = slicer.qMRMLSubjectHierarchyTreeView()
shTreeView.setMRMLScene(slicer.mrmlScene)
proxyModel = shTreeView.sortFilterProxyModel()
if plainTreeView:
    view = qt.QTreeView()
    view.setModel(proxyModel)
    view.setDragDropMode(qt.QAbstractItemView.InternalMove)
else:
    view = shTreeView
view.resize(400, 400)
view.show()
view.expandAll()
wait(200)
viewport = view.viewport()


def findIndex(name, parent=None):
    parent = parent if parent is not None else qt.QModelIndex()
    for row in range(proxyModel.rowCount(parent)):
        index = proxyModel.index(row, 0, parent)
        if proxyModel.data(index) == name:
            return index
        found = findIndex(name, index)
        if found.isValid():
            return found
    return qt.QModelIndex()


def sceneOrder():
    childIds = vtk.vtkIdList()
    shNode.GetItemChildren(folderP, childIds)
    return "".join(shNode.GetItemName(childIds.GetId(i)) for i in range(childIds.GetNumberOfIds()))


def treeOrder():
    parentIndex = findIndex("P")
    return "".join(str(proxyModel.data(proxyModel.index(row, 0, parentIndex))) for row in range(proxyModel.rowCount(parentIndex)))


def sendMouse(eventType, pos, buttons):
    button = qt.Qt.NoButton if eventType == qt.QEvent.MouseMove else qt.Qt.LeftButton
    event = qt.QMouseEvent(eventType, qt.QPointF(pos), qt.QPointF(viewport.mapToGlobal(pos)), button, buttons, qt.Qt.NoModifier)
    qt.QApplication.sendEvent(viewport, event)


log = []
model = shTreeView.model()
model.connect("rowsInserted(QModelIndex,int,int)", lambda parent, first, last: log.append(f"rowsInserted {first}"))
model.connect("rowsRemoved(QModelIndex,int,int)", lambda parent, first, last: log.append(f"rowsRemoved {first}"))
model.connect("aboutToReparentByDragAndDrop(vtkIdType,vtkIdType)", lambda item, parent: log.append("drop applied to scene"))

source = view.visualRect(findIndex("B")).center()
targetRect = view.visualRect(findIndex("D"))
target = qt.QPoint(targetRect.center().x(), targetRect.top() + 1)  # top edge of D: drop above D (below C)
view.setCurrentIndex(findIndex("B"))


def moveAndDrop():
    # Runs inside the drag's local event loop (QDrag::exec does not return until the drop)
    for step in range(1, 7):
        sendMouse(qt.QEvent.MouseMove, source + (target - source) * (min(step, 5) / 5.0), qt.Qt.LeftButton)
        slicer.app.processEvents()
    wait(100)
    sendMouse(qt.QEvent.MouseButtonRelease, target, qt.Qt.NoButton)
    log.append(f"dropped, drag still open: scene={sceneOrder()} tree={treeOrder()}")
    if slowDragEnd:
        wait(200)


qt.QTimer.singleShot(200, moveAndDrop)
sendMouse(qt.QEvent.MouseButtonPress, source, qt.Qt.LeftButton)
sendMouse(qt.QEvent.MouseMove, source + qt.QPoint(0, 1), qt.Qt.LeftButton)  # view enters dragging state
sendMouse(qt.QEvent.MouseMove, source + qt.QPoint(0, 30), qt.Qt.LeftButton)  # starts the drag; returns when the drag is finished
log.append(f"startDrag returned: scene={sceneOrder()} tree={treeOrder()}")
wait(300)

print("PLATFORM", slicer.app.platformName, "SLOW_DRAG_END", slowDragEnd, "PLAIN_TREE_VIEW", plainTreeView)
for line in log:
    print("LOG", line)
ok = sceneOrder() == "ACBD" and treeOrder() == "ACBD"
print(f"RESULT scene={sceneOrder()} tree={treeOrder()} {'PASS' if ok else 'FAIL'}")

shTreeView.setMRMLScene(None)
slicer.util.exit(0 if ok else 1)
