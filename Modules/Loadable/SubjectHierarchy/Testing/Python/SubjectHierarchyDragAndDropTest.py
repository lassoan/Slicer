import time
import unittest

import qt
import vtk

import slicer


class SubjectHierarchyDragAndDropTest(unittest.TestCase):
    """Test applying drag-and-drop in the subject hierarchy tree view to the subject hierarchy.

    A real drag operation (QDrag::exec) cannot be run without user interaction, therefore the test
    calls the model methods in the same order as QAbstractItemView::startDrag does:

    1. mimeData() is called for the dragged rows
    2. dropMimeData() inserts the rows at the drop position (the original rows are still in the model)
    3. when the drag operation is finished, the original rows are removed
    4. qMRMLSubjectHierarchyTreeView::startDrag calls finishDragAndDrop() to update the subject hierarchy

    See https://github.com/Slicer/Slicer/issues/9602
    """

    def setUp(self):
        slicer.mrmlScene.Clear(0)
        self.shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        self.treeView = slicer.qMRMLSubjectHierarchyTreeView()
        self.treeView.setMRMLScene(slicer.mrmlScene)
        self.model = self.treeView.model()

        self.folderP = self.shNode.CreateFolderItem(self.shNode.GetSceneItemID(), "P")
        self.folderQ = self.shNode.CreateFolderItem(self.shNode.GetSceneItemID(), "Q")
        self.items = {name: self.shNode.CreateFolderItem(self.folderP, name) for name in "ABCD"}
        slicer.app.processEvents()

    def tearDown(self):
        self.treeView.setMRMLScene(None)
        self.treeView = None
        self.model = None
        slicer.mrmlScene.Clear(0)

    def runTest(self):
        for testMethod in [
            self.test_DragDown,
            self.test_DragUp,
            self.test_DragToMiddle,
            self.test_DragToOtherFolder,
            self.test_DragCancelled,
        ]:
            self.setUp()
            testMethod()
            self.tearDown()

    def test_DragDown(self):
        self.dragAndDrop("B", self.folderP, 4)
        self.assertChildren(self.folderP, "ACDB")

    def test_DragUp(self):
        self.dragAndDrop("D", self.folderP, 0)
        self.assertChildren(self.folderP, "DABC")

    def test_DragToMiddle(self):
        self.dragAndDrop("B", self.folderP, 3)
        self.assertChildren(self.folderP, "ACBD")

    def test_DragToOtherFolder(self):
        self.dragAndDrop("B", self.folderQ, 0)
        self.assertChildren(self.folderP, "ACD")
        self.assertChildren(self.folderQ, "B")

    def test_DragCancelled(self):
        # Drag operation started but not dropped in the tree
        self.model.mimeData([self.findIndex("B")])
        self.model.finishDragAndDrop()
        self.assertChildren(self.folderP, "ABCD")
        # Drag-and-drop state is reset: item edits are applied immediately again
        self.model.setData(self.findIndex("B"), "B2")
        self.assertEqual(self.shNode.GetItemName(self.items["B"]), "B2")

    def dragAndDrop(self, name, targetParentItemID, row):
        index = self.findIndex(name)
        self.assertTrue(index.isValid())
        sourceIndex = qt.QPersistentModelIndex(index)
        mimeData = self.model.mimeData([index])
        self.assertTrue(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, row, 0, self.findIndex(self.shNode.GetItemName(targetParentItemID))))

        # The drag operation may take arbitrarily long to finish (on macOS the system drag session ends asynchronously).
        # The subject hierarchy must not be updated until then.
        originalChildren = self.childrenNames(self.folderP)
        self.processEvents(200)
        self.assertEqual(self.childrenNames(self.folderP), originalChildren)

        # Drag operation is finished: original row is removed, then the tree view applies the changes
        self.assertTrue(sourceIndex.isValid())
        self.model.removeRow(sourceIndex.row(), sourceIndex.parent())
        self.model.finishDragAndDrop()
        slicer.app.processEvents()

    def findIndex(self, name, parent=None):
        if parent is None:
            parent = qt.QModelIndex()
        for row in range(self.model.rowCount(parent)):
            index = self.model.index(row, 0, parent)
            if self.model.data(index) == name:
                return index
            found = self.findIndex(name, index)
            if found.isValid():
                return found
        return qt.QModelIndex()

    def childrenNames(self, parentItemID):
        childIds = vtk.vtkIdList()
        self.shNode.GetItemChildren(parentItemID, childIds)
        return "".join(self.shNode.GetItemName(childIds.GetId(i)) for i in range(childIds.GetNumberOfIds()))

    def modelChildrenNames(self, parentItemID):
        parentIndex = self.findIndex(self.shNode.GetItemName(parentItemID))
        return "".join(self.model.data(self.model.index(row, 0, parentIndex)) for row in range(self.model.rowCount(parentIndex)))

    def assertChildren(self, parentItemID, expectedNames):
        self.assertEqual(self.childrenNames(parentItemID), expectedNames)
        self.assertEqual(self.modelChildrenNames(parentItemID), expectedNames)

    def processEvents(self, durationMs):
        startTime = time.time()
        while time.time() - startTime < durationMs / 1000.0:
            slicer.app.processEvents()
            time.sleep(0.01)
