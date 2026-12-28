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

#include "vtkMRMLSegmentationDisplayPipeline.h"

// MRML includes
#include <vtkMRMLAbstractViewNode.h>
#include <vtkMRMLScene.h>
#include <vtkMRMLSegmentationDisplayNode.h>
#include <vtkMRMLSegmentationNode.h>

// SegmentationCore includes
#include <vtkSegmentation.h>

// VTK includes
#include <vtkProp.h>
#include <vtkRenderer.h>

// STD includes
#include <algorithm>

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline::vtkMRMLSegmentationDisplayPipeline() = default;

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline::~vtkMRMLSegmentationDisplayPipeline()
{
  vtkRenderer* renderer = this->GetRenderer();
  if (renderer)
  {
    for (vtkProp* prop : this->Props)
    {
      renderer->RemoveViewProp(prop);
    }
  }
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayNode* vtkMRMLSegmentationDisplayPipeline::GetSegmentationDisplayNode() const
{
  return vtkMRMLSegmentationDisplayNode::SafeDownCast(this->GetDisplayNode());
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationNode* vtkMRMLSegmentationDisplayPipeline::GetSegmentationNode() const
{
  return this->SegmentationNode;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::SetDisplayNode(vtkMRMLNode* displayNode)
{
  this->Superclass::SetDisplayNode(displayNode);
  this->UpdateSegmentationNodeObservation();
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::SetScene(vtkMRMLScene* scene)
{
  this->Superclass::SetScene(scene);
  // Updates are skipped while the scene is in batch processing mode, therefore update when it is finished.
  this->UpdateObservation(this->ObservedScene, scene, vtkMRMLScene::EndBatchProcessEvent);
  this->ObservedScene = scene;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::OnRendererAdded(vtkRenderer* renderer)
{
  if (!renderer)
  {
    return;
  }
  for (vtkProp* prop : this->Props)
  {
    if (!renderer->HasViewProp(prop))
    {
      renderer->AddViewProp(prop);
    }
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::OnRendererRemoved(vtkRenderer* renderer)
{
  if (!renderer)
  {
    return;
  }
  for (vtkProp* prop : this->Props)
  {
    renderer->RemoveViewProp(prop);
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::AddProp(vtkProp* prop)
{
  if (!prop || std::find(this->Props.begin(), this->Props.end(), prop) != this->Props.end())
  {
    return;
  }
  this->Props.emplace_back(prop);
  vtkRenderer* renderer = this->GetRenderer();
  if (renderer)
  {
    renderer->AddViewProp(prop);
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::RemoveProp(vtkProp* prop)
{
  auto propIt = std::find(this->Props.begin(), this->Props.end(), prop);
  if (propIt == this->Props.end())
  {
    return;
  }
  vtkRenderer* renderer = this->GetRenderer();
  if (renderer)
  {
    renderer->RemoveViewProp(prop);
  }
  this->Props.erase(propIt);
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::UpdateSegmentationNodeObservation()
{
  vtkMRMLSegmentationDisplayNode* displayNode = this->GetSegmentationDisplayNode();
  vtkMRMLSegmentationNode* segmentationNode = displayNode ? vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode()) : nullptr;
  if (segmentationNode == this->SegmentationNode)
  {
    return;
  }
  this->UpdateObservation(this->SegmentationNode,
                          segmentationNode,
                          { vtkCommand::ModifiedEvent, // segmentation object may be replaced
                            vtkMRMLTransformableNode::TransformModifiedEvent,
                            vtkMRMLDisplayableNode::DisplayModifiedEvent,
                            vtkSegmentation::RepresentationModified,
                            vtkSegmentation::SegmentAdded,
                            vtkSegmentation::SegmentRemoved,
                            vtkSegmentation::SegmentModified });
  this->SegmentationNode = segmentationNode;
  this->SegmentsModified = true;
  this->GeometryModified = true;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::OnUpdate(vtkObject* obj, unsigned long eventId, void* callData)
{
  if (obj && obj == this->SegmentationNode && eventId == vtkMRMLDisplayableNode::DisplayModifiedEvent)
  {
    // The pipeline is notified directly about changes of its own display node,
    // and changes of other display nodes of the segmentation are not relevant.
    for (int displayNodeIndex = 0; displayNodeIndex < this->SegmentationNode->GetNumberOfDisplayNodes(); ++displayNodeIndex)
    {
      if (callData && callData == this->SegmentationNode->GetNthDisplayNode(displayNodeIndex))
      {
        return;
      }
    }
  }

  if (obj != this->GetViewNode())
  {
    this->SegmentsModified = true;
  }
  const bool segmentationGeometryModified =
    (obj == this->SegmentationNode) //
    && (eventId == vtkMRMLTransformableNode::TransformModifiedEvent || eventId == vtkSegmentation::RepresentationModified);
  if (segmentationGeometryModified || obj == this->GetScene())
  {
    this->GeometryModified = true;
  }

  this->UpdateSegmentationNodeObservation();
  this->UpdateDisplay();
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline::UpdateFromMRML()
{
  vtkMRMLScene* scene = this->GetScene();
  if (scene && scene->IsBatchProcessing())
  {
    // The display is updated when batch processing is finished
    return;
  }
  if (!this->GetSegmentationDisplayNode() || !this->GetViewNode())
  {
    return;
  }
  this->UpdateSegmentPipelines();
  this->SegmentsModified = false;
  this->GeometryModified = false;
}
