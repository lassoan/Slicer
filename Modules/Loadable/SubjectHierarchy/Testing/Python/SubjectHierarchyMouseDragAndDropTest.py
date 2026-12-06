import time
import unittest

import qt
import vtk

import slicer


class SubjectHierarchyMouseDragAndDropTest(unittest.TestCase):
    """Drag-and-drop an item in the subject hierarchy tree using simulated mouse events.

    The mouse events drive Qt's own drag loop (QAbstractItemView::startDrag -> QDrag::exec -> drop ->
    request to remove the dragged row), so the complete drag-and-drop path of the view and the model is tested.

    This only works with a Qt platform plugin that uses Qt's in-process drag loop, such as "minimal"
    (with the native platform plugins the drag loop of the operating system reads the physical mouse).
    Therefore, the test is run with QT_QPA_PLATFORM=minimal and it is skipped with any other platform plugin.

    The drag operation may be finished long after the drop (on macOS it is finished asynchronously).
    This is simulated by processing events for a while after the drop, before the drag loop is left.
    The result must be the same in both cases, and in any view that uses the model.

    See https://github.com/Slicer/Slicer/issues/9602
    """

    def setUp(self):
        slicer.mrmlScene.Clear(0)
        self.shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        self.folderP = self.shNode.CreateFolderItem(self.shNode.GetSceneItemID(), "P")
        self.items = {name: self.shNode.CreateFolderItem(self.folderP, name) for name in "ABCD"}
        self.shTreeView = slicer.qMRMLSubjectHierarchyTreeView()
        self.shTreeView.setMRMLScene(slicer.mrmlScene)
        self.proxyModel = self.shTreeView.sortFilterProxyModel()
        self.view = None

    def tearDown(self):
        self.view = None
        self.shTreeView.setMRMLScene(None)
        self.shTreeView = None
        slicer.mrmlScene.Clear(0)

    def runTest(self):
        for testMethod in [
            self.test_TreeView,
            self.test_TreeViewDragFinishedLate,
            self.test_PlainTreeView,
            self.test_PlainTreeViewDragFinishedLate,
        ]:
            self.setUp()
            testMethod()
            self.tearDown()

    def test_TreeView(self):
        self.dragItemBAboveItemD(plainTreeView=False, dragFinishedLate=False)

    def test_TreeViewDragFinishedLate(self):
        self.dragItemBAboveItemD(plainTreeView=False, dragFinishedLate=True)

    def test_PlainTreeView(self):
        self.dragItemBAboveItemD(plainTreeView=True, dragFinishedLate=False)

    def test_PlainTreeViewDragFinishedLate(self):
        self.dragItemBAboveItemD(plainTreeView=True, dragFinishedLate=True)

    def dragItemBAboveItemD(self, plainTreeView, dragFinishedLate):
        if slicer.app.platformName != "minimal":
            self.skipTest("Drag-and-drop can only be simulated with the 'minimal' Qt platform plugin")

        if plainTreeView:
            # The model must work the same way in any view
            self.view = qt.QTreeView()
            self.view.setModel(self.proxyModel)
            self.view.setDragDropMode(qt.QAbstractItemView.InternalMove)
        else:
            self.view = self.shTreeView
        self.view.resize(400, 400)
        self.view.show()
        self.view.expandAll()
        self.processEvents(200)
        self.assertEqual(self.treeOrder(), "ABCD")

        log = []
        model = self.shTreeView.model()
        model.connect("rowsInserted(QModelIndex,int,int)", lambda parent, first, last: log.append("rowsInserted"))
        model.connect("rowsRemoved(QModelIndex,int,int)", lambda parent, first, last: log.append("rowsRemoved"))
        model.connect("aboutToReparentByDragAndDrop(vtkIdType,vtkIdType)", lambda item, parent: log.append("drop applied"))

        source = self.view.visualRect(self.findIndex("B")).center()
        targetRect = self.view.visualRect(self.findIndex("D"))
        target = qt.QPoint(targetRect.center().x(), targetRect.top() + 1)  # top edge of D: drop above D (below C)
        self.view.setCurrentIndex(self.findIndex("B"))

        def moveAndDrop():
            # Runs inside the event loop of the drag operation (QDrag::exec does not return until the drop)
            for step in range(1, 7):
                self.sendMouseEvent(qt.QEvent.MouseMove, source + (target - source) * (min(step, 5) / 5.0), qt.Qt.LeftButton)
                slicer.app.processEvents()
            self.processEvents(100)
            self.sendMouseEvent(qt.QEvent.MouseButtonRelease, target, qt.Qt.NoButton)
            # Each item must be in the model exactly once right after the drop
            log.append("dropped " + self.treeOrder())
            if dragFinishedLate:
                self.processEvents(200)
                log.append("drag still in progress " + self.sceneOrder() + " " + self.treeOrder())

        qt.QTimer.singleShot(200, moveAndDrop)
        self.sendMouseEvent(qt.QEvent.MouseButtonPress, source, qt.Qt.LeftButton)
        self.sendMouseEvent(qt.QEvent.MouseMove, source + qt.QPoint(0, 1), qt.Qt.LeftButton)  # view enters dragging state
        # Start the drag operation. It returns when the drag operation is finished.
        self.sendMouseEvent(qt.QEvent.MouseMove, source + qt.QPoint(0, 30), qt.Qt.LeftButton)
        log.append("drag finished " + self.treeOrder())
        self.processEvents(300)

        self.assertEqual(self.sceneOrder(), "ACBD")
        self.assertEqual(self.treeOrder(), "ACBD")
        if dragFinishedLate:
            # The drop is applied while the drag operation is still in progress
            self.assertEqual(log, ["dropped ABCD", "drop applied", "drag still in progress ACBD ACBD", "drag finished ACBD"])
        else:
            # The drop is applied after the drag operation is finished
            self.assertEqual(log, ["dropped ABCD", "drag finished ABCD", "drop applied"])

    def sendMouseEvent(self, eventType, position, buttons):
        viewport = self.view.viewport()
        button = qt.Qt.NoButton if eventType == qt.QEvent.MouseMove else qt.Qt.LeftButton
        event = qt.QMouseEvent(eventType, qt.QPointF(position), qt.QPointF(viewport.mapToGlobal(position)), button, buttons, qt.Qt.NoModifier)
        qt.QApplication.sendEvent(viewport, event)

    def findIndex(self, name, parent=None):
        if parent is None:
            parent = qt.QModelIndex()
        for row in range(self.proxyModel.rowCount(parent)):
            index = self.proxyModel.index(row, 0, parent)
            if self.proxyModel.data(index) == name:
                return index
            found = self.findIndex(name, index)
            if found.isValid():
                return found
        return qt.QModelIndex()

    def sceneOrder(self):
        childIds = vtk.vtkIdList()
        self.shNode.GetItemChildren(self.folderP, childIds)
        return "".join(self.shNode.GetItemName(childIds.GetId(i)) for i in range(childIds.GetNumberOfIds()))

    def treeOrder(self):
        parentIndex = self.findIndex("P")
        return "".join(str(self.proxyModel.data(self.proxyModel.index(row, 0, parentIndex))) for row in range(self.proxyModel.rowCount(parentIndex)))

    def processEvents(self, durationMs):
        startTime = time.time()
        while time.time() - startTime < durationMs / 1000.0:
            slicer.app.processEvents()
            time.sleep(0.01)
