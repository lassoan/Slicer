/*==============================================================================

  Program: 3D Slicer

  See COPYRIGHT.txt
  or http://www.slicer.org/copyright/copyright.txt for details.

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

==============================================================================*/

// Qt includes
#include <QApplication>
#include <QMimeData>
#include <QScopedPointer>

// qMRML includes
#include "qMRMLSceneTransformModel.h"
#include "qMRMLWidget.h"

// MRML includes
#include <vtkMRMLCoreTestingMacros.h>
#include <vtkMRMLLinearTransformNode.h>
#include <vtkMRMLModelNode.h>
#include <vtkMRMLScene.h>

// VTK includes
#include <vtkNew.h>

// STD includes
#include <iostream>
#include <vector>

// Test applying drag-and-drop in a scene model to the scene.
//
// A real drag operation (QDrag::exec) cannot be run without user interaction, therefore the test
// calls the model methods the same way as QAbstractItemView does:
//
// 1. mimeData() is called for the dragged rows when the drag operation is started
// 2. dropMimeData() is called when the nodes are dropped
// 3. removeRows() is called for the selected rows when the drag operation is finished
//
// The time between step 2 and 3 depends on the platform (on macOS the drag operation is finished
// asynchronously), therefore the result must be the same if the event loop is run between them.
// Each node must be in the model exactly once at all times.

namespace
{

//------------------------------------------------------------------------------
int countNodeRows(qMRMLSceneModel& model, const QModelIndex& parent = QModelIndex())
{
  int numberOfNodeRows = 0;
  for (int row = 0; row < model.rowCount(parent); ++row)
  {
    QModelIndex index = model.index(row, 0, parent);
    if (model.mrmlNodeFromIndex(index))
    {
      ++numberOfNodeRows;
    }
    numberOfNodeRows += countNodeRows(model, index);
  }
  return numberOfNodeRows;
}

//------------------------------------------------------------------------------
// Check that the model has exactly one row for each node, under the row of its parent transform
int checkModel(qMRMLSceneModel& model, vtkMRMLScene* scene)
{
  CHECK_INT(countNodeRows(model), scene->GetNumberOfNodes());
  for (int nodeIndex = 0; nodeIndex < scene->GetNumberOfNodes(); ++nodeIndex)
  {
    vtkMRMLNode* node = scene->GetNthNode(nodeIndex);
    QModelIndex index = model.indexFromNode(node);
    CHECK_BOOL(index.isValid(), true);
    vtkMRMLTransformableNode* transformableNode = vtkMRMLTransformableNode::SafeDownCast(node);
    vtkMRMLNode* parentNode = transformableNode ? transformableNode->GetParentTransformNode() : nullptr;
    if (index.parent() != (parentNode ? model.indexFromNode(parentNode) : model.mrmlSceneIndex()))
    {
      std::cerr << "Row of node " << node->GetID() << " is not in the row of its parent, it is in the row of "
                << (model.mrmlNodeFromIndex(index.parent()) ? model.mrmlNodeFromIndex(index.parent())->GetID() : "(not a node)") << std::endl;
      return EXIT_FAILURE;
    }
  }
  return EXIT_SUCCESS;
}

//------------------------------------------------------------------------------
// When the drag operation is finished, the view requests removal of the selected rows (the dragged nodes are selected)
int finishDrag(qMRMLSceneModel& model, const std::vector<vtkMRMLNode*>& nodes)
{
  for (vtkMRMLNode* node : nodes)
  {
    QModelIndex index = model.indexFromNode(node);
    CHECK_BOOL(index.isValid(), true);
    CHECK_BOOL(model.removeRow(index.row(), index.parent()), false);
  }
  return EXIT_SUCCESS;
}

//------------------------------------------------------------------------------
// Call the model as the view does when the nodes are dragged and then dropped into a node (nullptr: into the scene)
int dragAndDrop(qMRMLSceneModel& model, vtkMRMLScene* scene, const std::vector<vtkMRMLNode*>& nodes, vtkMRMLNode* newParentNode, bool dragFinishedBeforeDropApplied)
{
  std::vector<vtkMRMLTransformNode*> parentNodes;
  QModelIndexList indexes;
  for (vtkMRMLNode* node : nodes)
  {
    indexes << model.indexFromNode(node);
    parentNodes.push_back(vtkMRMLTransformableNode::SafeDownCast(node)->GetParentTransformNode());
  }
  QScopedPointer<QMimeData> mimeData(model.mimeData(indexes));
  CHECK_NOT_NULL(mimeData.data());
  const QModelIndex newParentIndex = newParentNode ? model.indexFromNode(newParentNode) : model.mrmlSceneIndex();
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, newParentIndex), true);
  // The drop is applied when the event loop is reached
  for (size_t nodeIndex = 0; nodeIndex < nodes.size(); ++nodeIndex)
  {
    CHECK_POINTER(vtkMRMLTransformableNode::SafeDownCast(nodes[nodeIndex])->GetParentTransformNode(), parentNodes[nodeIndex]);
  }
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  if (dragFinishedBeforeDropApplied)
  {
    CHECK_EXIT_SUCCESS(finishDrag(model, nodes));
    CHECK_EXIT_SUCCESS(checkModel(model, scene));
    QApplication::processEvents();
  }
  else
  {
    QApplication::processEvents();
    CHECK_EXIT_SUCCESS(checkModel(model, scene));
    CHECK_EXIT_SUCCESS(finishDrag(model, nodes));
  }
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  return EXIT_SUCCESS;
}

//------------------------------------------------------------------------------
int testDragAndDrop(bool dragFinishedBeforeDropApplied)
{
  vtkNew<vtkMRMLScene> scene;
  vtkNew<vtkMRMLLinearTransformNode> transformA;
  vtkNew<vtkMRMLLinearTransformNode> transformB;
  vtkNew<vtkMRMLLinearTransformNode> transformC;
  vtkNew<vtkMRMLModelNode> model1;
  vtkNew<vtkMRMLModelNode> model2;
  for (vtkMRMLNode* node : std::vector<vtkMRMLNode*>({ transformA, transformB, transformC, model1, model2 }))
  {
    scene->AddNode(node);
  }
  transformC->SetAndObserveTransformNodeID(transformB->GetID());

  // By default the model does not observe modifications of the nodes. The model must be updated after
  // drag-and-drop without that, too.
  qMRMLSceneTransformModel model;
  model.setMRMLScene(scene);
  CHECK_EXIT_SUCCESS(checkModel(model, scene));

  int numberOfReparentedNodes = 0;
  QObject::connect(&model, &qMRMLSceneModel::reparentedByDragAndDrop, [&numberOfReparentedNodes]() { ++numberOfReparentedNodes; });

  // Drop a node into a transform
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { model1 }, transformA, dragFinishedBeforeDropApplied));
  CHECK_POINTER(model1->GetParentTransformNode(), transformA);
  CHECK_INT(numberOfReparentedNodes, 1);

  // Drop into the current parent: nothing is changed
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { model1 }, transformA, dragFinishedBeforeDropApplied));
  CHECK_POINTER(model1->GetParentTransformNode(), transformA);
  CHECK_INT(numberOfReparentedNodes, 1);

  // Drop multiple nodes
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { model1, model2 }, transformC, dragFinishedBeforeDropApplied));
  CHECK_POINTER(model1->GetParentTransformNode(), transformC);
  CHECK_POINTER(model2->GetParentTransformNode(), transformC);
  CHECK_INT(numberOfReparentedNodes, 3);

  // A node cannot be dropped into itself or into its descendants
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { transformB }, transformB, dragFinishedBeforeDropApplied));
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { transformB }, transformC, dragFinishedBeforeDropApplied));
  CHECK_NULL(transformB->GetParentTransformNode());
  CHECK_POINTER(transformC->GetParentTransformNode(), transformB);
  CHECK_INT(numberOfReparentedNodes, 3);

  // A node that is dragged together with its parent remains the child of its parent
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { transformC, model1, transformB }, transformA, dragFinishedBeforeDropApplied));
  CHECK_POINTER(transformB->GetParentTransformNode(), transformA);
  CHECK_POINTER(transformC->GetParentTransformNode(), transformB);
  CHECK_POINTER(model1->GetParentTransformNode(), transformC);
  CHECK_INT(numberOfReparentedNodes, 4);

  // Drop into the scene
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { model2 }, nullptr, dragFinishedBeforeDropApplied));
  CHECK_NULL(model2->GetParentTransformNode());
  CHECK_INT(numberOfReparentedNodes, 5);
  CHECK_EXIT_SUCCESS(dragAndDrop(model, scene, { transformB }, nullptr, dragFinishedBeforeDropApplied));
  CHECK_NULL(transformB->GetParentTransformNode());
  CHECK_POINTER(model1->GetParentTransformNode(), transformC);
  CHECK_INT(numberOfReparentedNodes, 6);

  // Drag operation is started but the nodes are not dropped in the model
  delete model.mimeData({ model.indexFromNode(model2) });
  QApplication::processEvents();
  CHECK_NULL(model2->GetParentTransformNode());
  CHECK_EXIT_SUCCESS(checkModel(model, scene));

  // Only data of a drag operation that was started in this model is accepted, and only once
  QMimeData foreignMimeData;
  CHECK_BOOL(model.dropMimeData(&foreignMimeData, Qt::MoveAction, -1, -1, model.indexFromNode(transformA)), false);
  QScopedPointer<QMimeData> mimeData(model.mimeData({ model.indexFromNode(model2) }));
  CHECK_BOOL(model.dropMimeData(&foreignMimeData, Qt::MoveAction, -1, -1, model.indexFromNode(transformA)), false);
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::CopyAction, -1, -1, model.indexFromNode(transformA)), false);
  // Nodes can only be dropped into a node or into the scene
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, QModelIndex()), false);
  QApplication::processEvents();
  CHECK_NULL(model2->GetParentTransformNode());
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, model.indexFromNode(transformA)), true);
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, model.indexFromNode(transformC)), false);
  QApplication::processEvents();
  CHECK_POINTER(model2->GetParentTransformNode(), transformA);
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  CHECK_INT(numberOfReparentedNodes, 7);

  // Nodes are removed from the scene after they are dropped, before the drop is applied
  mimeData.reset(model.mimeData({ model.indexFromNode(model1), model.indexFromNode(model2) }));
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, model.mrmlSceneIndex()), true);
  scene->RemoveNode(model1);
  QApplication::processEvents();
  CHECK_NULL(model2->GetParentTransformNode());
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  mimeData.reset(model.mimeData({ model.indexFromNode(model2) }));
  CHECK_BOOL(model.dropMimeData(mimeData.data(), Qt::MoveAction, -1, -1, model.indexFromNode(transformC)), true);
  scene->RemoveNode(transformC);
  QApplication::processEvents();
  CHECK_NULL(model2->GetParentTransformNode());
  CHECK_EXIT_SUCCESS(checkModel(model, scene));

  // Rows of nodes are only removed when the nodes are removed from the scene
  QModelIndex index = model.indexFromNode(transformA);
  CHECK_BOOL(model.removeRows(index.row(), 1, index.parent()), false);
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  scene->RemoveNode(transformA);
  CHECK_BOOL(model.indexFromNode(transformA).isValid(), false);
  CHECK_EXIT_SUCCESS(checkModel(model, scene));
  scene->Clear(false);
  CHECK_INT(countNodeRows(model), 0);

  return EXIT_SUCCESS;
}

} // namespace

//------------------------------------------------------------------------------
int qMRMLSceneModelDragAndDropTest(int argc, char* argv[])
{
  qMRMLWidget::preInitializeApplication();
  QApplication app(argc, argv);
  qMRMLWidget::postInitializeApplication();

  CHECK_EXIT_SUCCESS(testDragAndDrop(true));
  CHECK_EXIT_SUCCESS(testDragAndDrop(false));

  return EXIT_SUCCESS;
}
