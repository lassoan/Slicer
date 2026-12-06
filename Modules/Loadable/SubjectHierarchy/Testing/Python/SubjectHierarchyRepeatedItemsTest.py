import copy
import os
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

import numpy as np
import vtk

import slicer


class SubjectHierarchyRepeatedItemsTest(unittest.TestCase):
    """Test loading of scenes that contain a subject hierarchy item or a segment multiple times.

    Earlier versions could save such scenes after drag-and-drop in the subject hierarchy tree
    (see https://github.com/Slicer/Slicer/issues/9602). Removing the extra item removed the node
    or the segment, too. When such a scene is loaded, only the first item and segment must be used.

    The scene files are created by saving a scene and then repeating items in the saved files.
    """

    def setUp(self):
        slicer.mrmlScene.Clear(0)
        self.tempDirectory = tempfile.TemporaryDirectory()

    def tearDown(self):
        slicer.mrmlScene.Clear(0)
        self.tempDirectory.cleanup()

    def runTest(self):
        for testMethod in [
            self.test_SceneWithoutRepeatedItems,
            self.test_RepeatedItems,
            self.test_RepeatedItemsWithDifferentIDs,
        ]:
            self.setUp()
            testMethod()
            self.tearDown()

    def test_SceneWithoutRepeatedItems(self):
        sceneFilePath, _ = self.saveScene()
        self.loadAndCheckScene(sceneFilePath)

    def test_RepeatedItems(self):
        # Scene saved in the session in which the items got repeated: the same item is in the scene multiple times
        sceneFilePath, segmentationFilePath = self.saveScene()
        self.repeatSegment(segmentationFilePath, 1)
        self.repeatItem(sceneFilePath, "name", "B")
        self.repeatItem(sceneFilePath, "dataNode", self.curveNodeID)
        self.repeatItem(sceneFilePath, "dataNode", self.modelNodeID)
        self.repeatItem(sceneFilePath, "name", "Folder")
        self.repeatItem(sceneFilePath, "dataNode", self.segmentationNodeID)
        self.loadAndCheckScene(sceneFilePath)

    def test_RepeatedItemsWithDifferentIDs(self):
        # Scene loaded and saved again after the items got repeated: the repeated items have different IDs
        sceneFilePath, segmentationFilePath = self.saveScene()
        self.repeatSegment(segmentationFilePath, 1)
        self.repeatItem(sceneFilePath, "name", "B", newItemIDs=True)
        self.repeatItem(sceneFilePath, "dataNode", self.curveNodeID, newItemIDs=True)
        self.repeatItem(sceneFilePath, "dataNode", self.modelNodeID, newItemIDs=True)
        self.repeatItem(sceneFilePath, "dataNode", self.segmentationNodeID, newItemIDs=True)
        self.loadAndCheckScene(sceneFilePath)

    def saveScene(self):
        """Create a scene, save it and return the path of the scene file and the segmentation file.
        Scene: Spheres (segmentation with segments A, B, C, D), Curve, Folder (Model)
        """
        voxels = np.zeros([8, 8, 8], dtype=np.uint8)
        for labelValue in range(1, 5):
            voxels[labelValue, 2:5, 2:5] = labelValue
        labelmapNode = slicer.util.addVolumeFromArray(voxels, nodeClassName="vtkMRMLLabelMapVolumeNode")
        segmentationNode = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLSegmentationNode", "Spheres")
        slicer.modules.segmentations.logic().ImportLabelmapToSegmentationNode(labelmapNode, segmentationNode)
        slicer.mrmlScene.RemoveNode(labelmapNode)
        segmentation = segmentationNode.GetSegmentation()
        self.assertEqual(segmentation.GetNumberOfSegments(), 4)
        for segmentIndex, segmentName in enumerate("ABCD"):
            segmentation.GetNthSegment(segmentIndex).SetName(segmentName)
        self.segmentationNodeID = segmentationNode.GetID()

        curveNode = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLMarkupsClosedCurveNode", "Curve")
        for position in [(0, 0, 0), (10, 0, 0), (0, 10, 0)]:
            curveNode.AddControlPoint(*position)
        self.curveNodeID = curveNode.GetID()

        shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        folderItemID = shNode.CreateFolderItem(shNode.GetSceneItemID(), "Folder")
        modelNode = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLModelNode", "Model")
        shNode.SetItemParent(shNode.GetItemByDataNode(modelNode), folderItemID)
        self.modelNodeID = modelNode.GetID()
        slicer.app.processEvents()
        self.checkScene()

        sceneBundleFilePath = os.path.join(self.tempDirectory.name, "scene.mrb")
        self.assertTrue(slicer.util.saveScene(sceneBundleFilePath))
        sceneDirectory = os.path.join(self.tempDirectory.name, "scene")
        with zipfile.ZipFile(sceneBundleFilePath) as sceneBundleFile:
            sceneBundleFile.extractall(sceneDirectory)
        sceneFilePath = None
        segmentationFilePath = None
        for directory, _, fileNames in os.walk(sceneDirectory):
            for fileName in fileNames:
                if fileName.endswith(".mrml"):
                    sceneFilePath = os.path.join(directory, fileName)
                elif fileName.endswith(".seg.nrrd"):
                    segmentationFilePath = os.path.join(directory, fileName)
        self.assertIsNotNone(sceneFilePath)
        self.assertIsNotNone(segmentationFilePath)
        return sceneFilePath, segmentationFilePath

    def repeatItem(self, sceneFilePath, attributeName, attributeValue, newItemIDs=False):
        """Add a copy of a subject hierarchy item (and of its children) to the end of the list of children of its parent"""
        tree = ET.parse(sceneFilePath)
        itemElements = [element for element in tree.iter("SubjectHierarchyItem") if element.get(attributeName) == attributeValue]
        self.assertGreater(len(itemElements), 0)
        itemElement = itemElements[0]
        parentElement = next(element for element in tree.iter("SubjectHierarchyItem") if itemElement in list(element))
        repeatedItemElement = copy.deepcopy(itemElement)
        if newItemIDs:
            nextItemID = max(int(element.get("id")) for element in tree.iter("SubjectHierarchyItem")) + 1
            for element in repeatedItemElement.iter("SubjectHierarchyItem"):
                oldItemID = element.get("id")
                element.set("id", str(nextItemID))
                for childElement in list(element):
                    self.assertEqual(childElement.get("parent"), oldItemID)
                    childElement.set("parent", str(nextItemID))
                nextItemID += 1
        parentElement.append(repeatedItemElement)
        tree.write(sceneFilePath, encoding="UTF-8", xml_declaration=True)

    def repeatSegment(self, segmentationFilePath, segmentIndex):
        """Add a copy of the metadata of a segment to the header of the segmentation file"""
        with open(segmentationFilePath, "rb") as segmentationFile:
            content = segmentationFile.read()
        headerSize = content.index(b"\n\n")
        headerLines = content[:headerSize].split(b"\n")
        segmentPrefix = b"Segment%d_" % segmentIndex
        numberOfSegments = len([line for line in headerLines if line.startswith(b"Segment") and b"_ID:=" in line])
        repeatedSegmentPrefix = b"Segment%d_" % numberOfSegments
        repeatedLines = [repeatedSegmentPrefix + line[len(segmentPrefix) :] for line in headerLines if line.startswith(segmentPrefix)]
        self.assertGreater(len(repeatedLines), 0)
        with open(segmentationFilePath, "wb") as segmentationFile:
            segmentationFile.write(b"\n".join(headerLines + repeatedLines) + content[headerSize:])

    def loadAndCheckScene(self, sceneFilePath):
        slicer.mrmlScene.Clear(0)
        slicer.util.loadScene(sceneFilePath)
        slicer.app.processEvents()
        self.checkScene()

        # Removing an item must only remove its own node or segment
        shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        segmentationNode = slicer.mrmlScene.GetNodeByID(self.segmentationNodeID)
        segmentationItemID = shNode.GetItemByDataNode(segmentationNode)
        shNode.RemoveItem(self.childrenIDs(segmentationItemID)[1])
        slicer.app.processEvents()
        segmentation = segmentationNode.GetSegmentation()
        self.assertEqual([segmentation.GetNthSegment(index).GetName() for index in range(segmentation.GetNumberOfSegments())], ["A", "C", "D"])
        self.assertEqual(self.childrenNames(segmentationItemID), ["A", "C", "D"])
        shNode.RemoveItem(shNode.GetItemByDataNode(slicer.mrmlScene.GetNodeByID(self.curveNodeID)))
        slicer.app.processEvents()
        self.assertIsNone(slicer.mrmlScene.GetNodeByID(self.curveNodeID))
        self.assertEqual(self.childrenNames(shNode.GetSceneItemID()), ["Spheres", "Folder"])

    def checkScene(self):
        """Check that each node and segment is in the scene and has exactly one subject hierarchy item"""
        shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        self.assertEqual(self.childrenNames(shNode.GetSceneItemID()), ["Spheres", "Curve", "Folder"])
        allItemIDs = vtk.vtkIdList()
        shNode.GetItemChildren(shNode.GetSceneItemID(), allItemIDs, True)
        self.assertEqual(allItemIDs.GetNumberOfIds(), 8)
        for nodeID in [self.segmentationNodeID, self.curveNodeID, self.modelNodeID]:
            node = slicer.mrmlScene.GetNodeByID(nodeID)
            self.assertIsNotNone(node)
            itemIDs = [allItemIDs.GetId(index) for index in range(allItemIDs.GetNumberOfIds()) if shNode.GetItemDataNode(allItemIDs.GetId(index)) == node]
            self.assertEqual(len(itemIDs), 1)
            self.assertEqual(shNode.GetItemByDataNode(node), itemIDs[0])

        segmentationNode = slicer.mrmlScene.GetNodeByID(self.segmentationNodeID)
        segmentation = segmentationNode.GetSegmentation()
        self.assertEqual([segmentation.GetNthSegment(index).GetName() for index in range(segmentation.GetNumberOfSegments())], ["A", "B", "C", "D"])
        self.assertEqual(len(set(segmentation.GetSegmentIDs())), 4)
        segmentItemIDs = self.childrenIDs(shNode.GetItemByDataNode(segmentationNode))
        self.assertEqual([shNode.GetItemName(itemID) for itemID in segmentItemIDs], ["A", "B", "C", "D"])
        self.assertEqual([shNode.GetItemAttribute(itemID, "segmentID") for itemID in segmentItemIDs], list(segmentation.GetSegmentIDs()))

        folderItemID = shNode.GetItemChildWithName(shNode.GetSceneItemID(), "Folder")
        self.assertEqual(self.childrenNames(folderItemID), ["Model"])

    def childrenIDs(self, parentItemID):
        childIDs = vtk.vtkIdList()
        slicer.mrmlScene.GetSubjectHierarchyNode().GetItemChildren(parentItemID, childIDs)
        return [childIDs.GetId(index) for index in range(childIDs.GetNumberOfIds())]

    def childrenNames(self, parentItemID):
        shNode = slicer.mrmlScene.GetSubjectHierarchyNode()
        return [shNode.GetItemName(childID) for childID in self.childrenIDs(parentItemID)]
