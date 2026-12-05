"""Reproduction script from Slicer issue #9602 (no data needed). Paste into the Python console or run with --python-script.

Before the fix: step 2 reports 5 segments (B twice) and it is saved/reloaded that way.
After the fix: 4 segments, each once, at every step (a warning is logged about the repeated item).
"""

import os
import tempfile

import vtk

import slicer

slicer.mrmlScene.Clear(0)
node = slicer.mrmlScene.AddNewNodeByClass("vtkMRMLSegmentationNode", "Spheres")
node.CreateDefaultDisplayNodes()
for i, name in enumerate("ABCD"):
    sphere = vtk.vtkSphereSource()
    sphere.SetCenter(30 * i, 0, 0)
    sphere.SetRadius(10)
    sphere.Update()
    node.AddSegmentFromClosedSurfaceRepresentation(sphere.GetOutput(), name)


def report(label):
    node = slicer.util.getNode("Spheres")
    seg = node.GetSegmentation()
    sh = slicer.mrmlScene.GetSubjectHierarchyNode()
    kids = vtk.vtkIdList()
    sh.GetItemChildren(sh.GetItemByDataNode(node), kids)
    order = [seg.GetSegment(seg.GetNthSegmentID(i)).GetName() for i in range(seg.GetNumberOfSegments())]
    tree = [sh.GetItemName(kids.GetId(i)) for i in range(kids.GetNumberOfIds())]
    print(f"{label}: GetNumberOfSegments() = {seg.GetNumberOfSegments()}, order {order}, tree {tree}")
    return seg, sh, kids


seg, sh, kids = report("1. made")
a, b, c, d = (kids.GetId(i) for i in range(4))
reordered = vtk.vtkIdList()
for item in (b, a, c, d, b):
    reordered.InsertNextId(item)
sh.ReorderItemChildren(sh.GetItemByDataNode(node), reordered)
report("2. reordered, B listed twice")

path = os.path.join(tempfile.mkdtemp(), "spheres.mrb")
slicer.util.saveScene(path)
slicer.mrmlScene.Clear(0)
slicer.util.loadScene(path)
report("3. saved and reopened")
