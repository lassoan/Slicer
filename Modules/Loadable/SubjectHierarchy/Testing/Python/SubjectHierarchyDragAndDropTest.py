import unittest

import qt
import vtk

import slicer


class SubjectHierarchyDragAndDropTest(unittest.TestCase):
    """Test applying drag-and-drop in the subject hierarchy tree view to the subject hierarchy.

    A real drag operation (QDrag::exec) cannot be run without user interaction, therefore the test
    calls the model methods the same way as QAbstractItemView does:

    1. mimeData() is called for the dragged rows when the drag operation is started
    2. dropMimeData() is called when the items are dropped
    3. removeRows() is called for the selected rows when the drag operation is finished

    The time between step 2 and 3 depends on the platform (on macOS the drag operation is finished
    asynchronously), therefore the result must be the same if the event loop is run between them.
    Each item must be in the model exactly once at all times.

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

        self.reparentedItems = []
        self.model.connect("aboutToReparentByDragAndDrop(vtkIdType,vtkIdType)", lambda itemID, parentItemID: self.reparentedItems.append(itemID))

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
            self.test_DropAtSamePosition,
            self.test_DropOnParent,
            self.test_DragToOtherFolder,
            self.test_DragMultipleItems,
            self.test_DragMultipleItemsToOtherFolder,
            self.test_DragItemWithChild,
            self.test_DragCancelled,
            self.test_ItemEditedWhileDragging,
            self.test_DropOnItself,
            self.test_DropForeignData,
            self.test_ItemRemovedAfterDrop,
            self.test_RowsCannotBeRemoved,
            self.test_ItemsMovedInSubjectHierarchy,
            self.test_DragSegment,
            self.test_DragSegmentsToOtherSegmentation,
            self.test_DragLabelmapToSegmentation,
        ]:
            self.setUp()
            testMethod()
            self.tearDown()

    def test_DragDown(self):
        self.checkDragAndDrop("B", "P", 4, {"P": "ACDB"})

    def test_DragUp(self):
        self.checkDragAndDrop("D", "P", 0, {"P": "DABC"})

    def test_DragToMiddle(self):
        self.checkDragAndDrop("B", "P", 3, {"P": "ACBD"})

    def test_DropAtSamePosition(self):
        # Dropped right above or below itself
        self.checkDragAndDrop("B", "P", 1, {"P": "ABCD"})
        self.checkDragAndDrop("B", "P", 2, {"P": "ABCD"})

    def test_DropOnParent(self):
        # Dropped on the parent item (not between rows): the item becomes the last child
        self.checkDragAndDrop("B", "P", -1, {"P": "ACDB"})

    def test_DragToOtherFolder(self):
        self.checkDragAndDrop("B", "Q", 0, {"P": "ACD", "Q": "B"})
        self.checkDragAndDrop("B", "Q", -1, {"P": "ACD", "Q": "B"})
        self.checkDragAndDrop("B", "C", -1, {"P": "ACD", "C": "B"})

    def test_DragMultipleItems(self):
        self.checkDragAndDrop("AC", "P", 4, {"P": "BDAC"})
        self.checkDragAndDrop("CA", "P", 4, {"P": "BDAC"})
        self.checkDragAndDrop("BD", "P", 1, {"P": "ABDC"})
        self.checkDragAndDrop("BC", "P", 2, {"P": "ABCD"})

    def test_DragMultipleItemsToOtherFolder(self):
        self.checkDragAndDrop("BC", "Q", 0, {"P": "AD", "Q": "BC"})

    def test_DragItemWithChild(self):
        # An item that is dragged together with its parent remains the child of its parent
        self.shNode.SetItemParent(self.items["D"], self.items["C"])
        slicer.app.processEvents()
        self.dragAndDrop("CD", "Q", 0)
        self.assertChildren({"P": "AB", "Q": "C", "C": "D"})
        self.assertEqual(self.reparentedItems, [self.items["C"]])

    def test_DragCancelled(self):
        # Drag operation is started but the items are not dropped in the tree
        mimeData = self.model.mimeData([self.findIndex("B")])
        mimeData.deleteLater()
        slicer.app.processEvents()
        self.assertChildren({"P": "ABCD"})
        self.assertEqual(self.reparentedItems, [])
        # The next drag-and-drop is not affected
        self.dragAndDrop("C", "P", 0)
        self.assertChildren({"P": "CABD"})
        self.assertEqual(self.reparentedItems, [self.items["C"]])

    def test_ItemEditedWhileDragging(self):
        # An item is modified while items are dragged: the modification must be applied
        # immediately and it must not be handled as a drop.
        mimeData = self.model.mimeData([self.findIndex("B")])
        self.model.setData(self.findIndex("C"), "C2")
        self.assertEqual(self.shNode.GetItemName(self.items["C"]), "C2")
        mimeData.deleteLater()
        slicer.app.processEvents()
        self.assertEqual(self.reparentedItems, [])
        self.assertEqual(self.childrenIDs(self.folderP), [self.items[name] for name in "ABCD"])

    def test_DropOnItself(self):
        # An item cannot be moved into itself or into its descendants
        self.shNode.SetItemParent(self.items["D"], self.items["C"])
        slicer.app.processEvents()
        for targetParentItemName in ["C", "D"]:
            self.dragAndDrop("C", targetParentItemName, -1)
            self.assertChildren({"P": "ABC", "C": "D"})
            self.assertEqual(self.childrenIDs(self.items["D"]), [])
            self.assertEqual(self.reparentedItems, [])

    def test_DropForeignData(self):
        # Only data of a drag operation that was started in this model is accepted
        parentIndex = self.findIndex("P")
        mimeData = qt.QMimeData()
        mimeData.setUrls([qt.QUrl("mrml://scene/subjecthierarchy/item?id=%d" % self.items["B"])])
        self.assertFalse(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, 4, 0, parentIndex))
        draggedMimeData = self.model.mimeData([self.findIndex("C")])
        self.assertFalse(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, 4, 0, parentIndex))
        self.assertFalse(self.model.dropMimeData(draggedMimeData, qt.Qt.CopyAction, 4, 0, parentIndex))
        slicer.app.processEvents()
        self.assertChildren({"P": "ABCD"})
        self.assertEqual(self.reparentedItems, [])
        # The data can be dropped only once
        self.assertTrue(self.model.dropMimeData(draggedMimeData, qt.Qt.MoveAction, 4, 0, parentIndex))
        self.assertFalse(self.model.dropMimeData(draggedMimeData, qt.Qt.MoveAction, 0, 0, parentIndex))
        slicer.app.processEvents()
        self.assertChildren({"P": "ABDC"})

    def test_ItemRemovedAfterDrop(self):
        # Items are removed from the scene after they are dropped, before the drop is applied
        mimeData = self.model.mimeData([self.findIndex("B"), self.findIndex("C")])
        self.assertTrue(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, 0, 0, self.findIndex("Q")))
        self.shNode.RemoveItem(self.items["B"])
        slicer.app.processEvents()
        self.assertChildren({"P": "AD", "Q": "C"})

        mimeData = self.model.mimeData([self.findIndex("A")])
        self.assertTrue(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, 0, 0, self.findIndex("Q")))
        self.shNode.RemoveItem(self.folderQ)
        slicer.app.processEvents()
        self.assertChildren({"P": "AD"})

    def test_RowsCannotBeRemoved(self):
        # Rows are removed from the model only when items are removed from the subject hierarchy
        parentIndex = self.findIndex("P")
        self.assertFalse(self.model.removeRows(0, 2, parentIndex))
        self.assertFalse(self.model.removeRow(3, parentIndex))
        self.assertChildren({"P": "ABCD"})
        self.shNode.RemoveItem(self.items["B"])
        slicer.app.processEvents()
        self.assertChildren({"P": "ACD"})
        slicer.mrmlScene.Clear(0)
        slicer.app.processEvents()
        self.assertFalse(self.findIndex("P").isValid())

    def test_ItemsMovedInSubjectHierarchy(self):
        # Items are moved in the subject hierarchy (not by drag-and-drop): the model must follow the
        # subject hierarchy, without changing the position of other items in the subject hierarchy.
        self.shNode.SetItemParent(self.items["B"], self.items["C"])
        self.assertChildren({"P": "ACD", "C": "B"})
        self.shNode.SetItemParent(self.items["A"], self.items["D"])
        self.assertChildren({"P": "CD", "C": "B", "D": "A"})
        self.shNode.MoveItem(self.items["D"], self.items["C"])
        self.assertChildren({"P": "DC", "C": "B", "D": "A"})
        self.shNode.SetItemParent(self.items["B"], self.folderP)
        self.assertChildren({"P": "DCB", "D": "A"})
        slicer.app.processEvents()
        self.assertChildren({"P": "DCB", "D": "A"})
        self.assertEqual(self.reparentedItems, [])

    def test_DragSegment(self):
        # Reordering segments in the tree changes the order of segments in the segmentation
        for dragFinishedBeforeDropApplied in [True, False]:
            segmentationNode = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLSegmentationNode", "S")
            segmentation = segmentationNode.GetSegmentation()
            segmentIDs = [segmentation.AddEmptySegment("", name) for name in "KLMN"]
            slicer.app.processEvents()
            self.dragAndDrop("N", "S", 1, dragFinishedBeforeDropApplied)
            self.assertChildren({"S": "KNLM"})
            self.assertEqual(list(segmentation.GetSegmentIDs()), [segmentIDs[index] for index in [0, 3, 1, 2]])
            slicer.mrmlScene.RemoveNode(segmentationNode)
            slicer.app.processEvents()

    def test_DragSegmentsToOtherSegmentation(self):
        # A segment that is moved to another segmentation gets a new subject hierarchy item.
        # The new item must be at the drop position and it must be selected.
        for dragFinishedBeforeDropApplied in [True, False]:
            segmentationNodes = {}
            for nodeName, segmentNames in [("S", "KLMN"), ("T", "XYZ")]:
                segmentationNodes[nodeName] = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLSegmentationNode", nodeName)
                for segmentName in segmentNames:
                    segmentationNodes[nodeName].GetSegmentation().AddEmptySegment(segmentName, segmentName)
            slicer.app.processEvents()
            self.dragAndDrop("LN", "T", 1, dragFinishedBeforeDropApplied)
            self.assertChildren({"S": "KM", "T": "XLNYZ"})
            self.assertEqual("".join(segmentationNodes["S"].GetSegmentation().GetSegmentIDs()), "KM")
            self.assertEqual("".join(segmentationNodes["T"].GetSegmentation().GetSegmentIDs()), "XLNYZ")
            selectedItemIDs = vtk.vtkIdList()
            self.treeView.currentItems(selectedItemIDs)
            self.assertEqual(sorted(selectedItemIDs.GetId(i) for i in range(selectedItemIDs.GetNumberOfIds())), sorted([self.itemByName("L"), self.itemByName("N")]))
            for segmentationNode in segmentationNodes.values():
                slicer.mrmlScene.RemoveNode(segmentationNode)
            slicer.app.processEvents()

    def test_DragLabelmapToSegmentation(self):
        # A labelmap volume that is dropped into a segmentation is imported: the volume is not moved, and
        # the items of the new segments must be at the drop position.
        import numpy as np

        for dragFinishedBeforeDropApplied in [True, False]:
            segmentationNode = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLSegmentationNode", "T")
            for segmentName in "XYZ":
                segmentationNode.GetSegmentation().AddEmptySegment(segmentName, segmentName)
            voxels = np.zeros([4, 4, 4], dtype=np.uint8)
            voxels[1, 1, 1] = 1
            voxels[2, 2, 2] = 2
            labelmapNode = slicer.util.addVolumeFromArray(voxels, name="V", nodeClassName="vtkMRMLLabelMapVolumeNode")
            slicer.app.processEvents()
            labelmapParentItemID = self.shNode.GetItemParent(self.itemByName("V"))
            self.dragAndDrop("V", "T", 1, dragFinishedBeforeDropApplied)
            self.assertEqual(self.shNode.GetItemParent(self.itemByName("V")), labelmapParentItemID)
            segmentation = segmentationNode.GetSegmentation()
            segmentNames = [segmentation.GetSegment(segmentID).GetName() for segmentID in segmentation.GetSegmentIDs()]
            self.assertEqual(len(segmentNames), 5)
            self.assertEqual([segmentNames[index] for index in [0, 3, 4]], ["X", "Y", "Z"])
            self.assertChildren({"T": "".join(segmentNames)})
            slicer.mrmlScene.RemoveNode(segmentationNode)
            slicer.mrmlScene.RemoveNode(labelmapNode)
            slicer.app.processEvents()

    def checkDragAndDrop(self, names, targetParentItemName, row, expectedChildren):
        """Drag-and-drop items of a newly created scene and check the result. It is tested with the drag operation
        finished both before and after the drop is applied to the subject hierarchy.
        """
        for dragFinishedBeforeDropApplied in [True, False]:
            self.tearDown()
            self.setUp()
            self.dragAndDrop(names, targetParentItemName, row, dragFinishedBeforeDropApplied)
            self.assertChildren(expectedChildren)
            self.assertEqual(sorted(self.reparentedItems), sorted(self.items[name] for name in names))

    def dragAndDrop(self, names, targetParentItemName, row, dragFinishedBeforeDropApplied=False):
        """Call the model as the view does when the named items are dragged and then dropped before the specified row
        of the target parent item (row -1: dropped on the target parent item).
        """
        allChildren = self.allChildren()
        reparentedItems = list(self.reparentedItems)
        mimeData = self.model.mimeData([self.findIndex(name) for name in names])
        self.assertTrue(self.model.dropMimeData(mimeData, qt.Qt.MoveAction, row, 0, self.findIndex(targetParentItemName)))
        # The drop is applied when the event loop is reached
        self.assertChildren(allChildren)
        self.assertEqual(self.reparentedItems, reparentedItems)
        if dragFinishedBeforeDropApplied:
            self.finishDrag(names)
            self.assertChildren(allChildren)
            slicer.app.processEvents()
        else:
            slicer.app.processEvents()
            allChildren = self.allChildren()
            self.finishDrag(names)
            self.assertChildren(allChildren)
        mimeData.deleteLater()
        slicer.app.processEvents()

    def finishDrag(self, names):
        """When the drag operation is finished, the view requests removal of the selected rows (the dragged items are selected)"""
        for name in names:
            index = self.findIndex(name)
            self.assertTrue(index.isValid())
            self.assertFalse(self.model.removeRow(index.row(), index.parent()))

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

    def itemByName(self, name):
        allItemIDs = vtk.vtkIdList()
        self.shNode.GetItemChildren(self.shNode.GetSceneItemID(), allItemIDs, True)
        itemIDs = [allItemIDs.GetId(i) for i in range(allItemIDs.GetNumberOfIds()) if self.shNode.GetItemName(allItemIDs.GetId(i)) == name]
        self.assertEqual(len(itemIDs), 1, name)
        return itemIDs[0]

    def childrenIDs(self, parentItemID):
        childIds = vtk.vtkIdList()
        self.shNode.GetItemChildren(parentItemID, childIds)
        return [childIds.GetId(i) for i in range(childIds.GetNumberOfIds())]

    def childrenNames(self, parentItemID):
        return "".join(self.shNode.GetItemName(childID) for childID in self.childrenIDs(parentItemID))

    def modelChildrenNames(self, parentItemID):
        parentIndex = self.findIndex(self.shNode.GetItemName(parentItemID))
        return "".join(self.model.data(self.model.index(row, 0, parentIndex)) for row in range(self.model.rowCount(parentIndex)))

    def allChildren(self):
        """Get names of children in the subject hierarchy for each item that has children"""
        allItemIDs = vtk.vtkIdList()
        self.shNode.GetItemChildren(self.shNode.GetSceneItemID(), allItemIDs, True)
        allChildren = {}
        for itemIndex in range(allItemIDs.GetNumberOfIds()):
            itemID = allItemIDs.GetId(itemIndex)
            if self.childrenIDs(itemID):
                allChildren[self.shNode.GetItemName(itemID)] = self.childrenNames(itemID)
        return allChildren

    def assertChildren(self, expectedChildren):
        """Check that the items have the expected children, both in the subject hierarchy and in the model"""
        for parentItemName, expectedNames in expectedChildren.items():
            parentItemID = self.itemByName(parentItemName)
            self.assertEqual(self.childrenNames(parentItemID), expectedNames, parentItemName)
            self.assertEqual(self.modelChildrenNames(parentItemID), expectedNames, parentItemName)
