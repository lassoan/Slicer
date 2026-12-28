/*==============================================================================

  Copyright (c) Laboratory for Percutaneous Surgery (PerkLab)
  Queen's University, Kingston, ON, Canada. All Rights Reserved.

  See COPYRIGHT.txt
  or http://www.slicer.org/copyright/copyright.txt for details.

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  This file was originally developed by Csaba Pinter, PerkLab, Queen's University
  and was supported through the Applied Cancer Research Unit program of Cancer Care
  Ontario with funds provided by the Ontario Ministry of Health and Long-Term Care

==============================================================================*/

// MRMLDisplayableManager includes
#include "vtkMRMLSegmentationsDisplayableManager3D.h"

#include "vtkMRMLSegmentationDisplayPipeline3D.h"

// LayerDM includes
#include "vtkMRMLLayerDisplayableManager.h"

// MRML includes
#include <vtkMRMLDisplayableManagerGroup.h>
#include <vtkMRMLScene.h>
#include <vtkMRMLSegmentationDisplayNode.h>

// VTK includes
#include <vtkCellPicker.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkProp3D.h>
#include <vtkProp3DCollection.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>

// STD includes
#include <string>
#include <utility>
#include <vector>

//---------------------------------------------------------------------------
vtkStandardNewMacro(vtkMRMLSegmentationsDisplayableManager3D);

//---------------------------------------------------------------------------
class vtkMRMLSegmentationsDisplayableManager3D::vtkInternal
{
public:
  vtkInternal(vtkMRMLSegmentationsDisplayableManager3D* external)
    : External(external)
  {
    this->CellPicker = vtkSmartPointer<vtkCellPicker>::New();
    this->CellPicker->SetTolerance(0.00001);
  }

  /// Get the pipelines that display segmentations in this view. The pipelines are owned by the layer displayable manager.
  std::vector<std::pair<vtkMRMLSegmentationDisplayNode*, vtkMRMLSegmentationDisplayPipeline3D*>> GetPipelines();

  /// Picker of segment prop in renderer
  vtkSmartPointer<vtkCellPicker> CellPicker;

  /// Last picked segmentation display node ID
  std::string PickedDisplayNodeID;

  /// Last picked segment ID
  std::string PickedSegmentID;

private:
  vtkMRMLSegmentationsDisplayableManager3D* External;
};

//---------------------------------------------------------------------------
std::vector<std::pair<vtkMRMLSegmentationDisplayNode*, vtkMRMLSegmentationDisplayPipeline3D*>>
vtkMRMLSegmentationsDisplayableManager3D::vtkInternal::GetPipelines()
{
  std::vector<std::pair<vtkMRMLSegmentationDisplayNode*, vtkMRMLSegmentationDisplayPipeline3D*>> pipelines;
  vtkMRMLScene* scene = this->External->GetMRMLScene();
  vtkMRMLDisplayableManagerGroup* group = this->External->GetMRMLDisplayableManagerGroup();
  vtkMRMLLayerDisplayableManager* layerDisplayableManager =
    group ? vtkMRMLLayerDisplayableManager::SafeDownCast(group->GetDisplayableManagerByClassName("vtkMRMLLayerDisplayableManager")) : nullptr;
  if (!scene || !layerDisplayableManager)
  {
    return pipelines;
  }
  std::vector<vtkMRMLNode*> displayNodes;
  scene->GetNodesByClass("vtkMRMLSegmentationDisplayNode", displayNodes);
  for (vtkMRMLNode* node : displayNodes)
  {
    vtkMRMLSegmentationDisplayNode* displayNode = vtkMRMLSegmentationDisplayNode::SafeDownCast(node);
    vtkMRMLSegmentationDisplayPipeline3D* pipeline = vtkMRMLSegmentationDisplayPipeline3D::SafeDownCast(layerDisplayableManager->GetNodePipeline(node));
    if (displayNode && displayNode->GetID() && pipeline)
    {
      pipelines.emplace_back(displayNode, pipeline);
    }
  }
  return pipelines;
}

//---------------------------------------------------------------------------
// vtkMRMLSegmentationsDisplayableManager3D methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationsDisplayableManager3D::vtkMRMLSegmentationsDisplayableManager3D()
{
  this->Internal = new vtkInternal(this);
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationsDisplayableManager3D::~vtkMRMLSegmentationsDisplayableManager3D()
{
  delete this->Internal;
  this->Internal = nullptr;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationsDisplayableManager3D::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "vtkMRMLSegmentationsDisplayableManager3D: " << this->GetClassName() << "\n";
}

//---------------------------------------------------------------------------
int vtkMRMLSegmentationsDisplayableManager3D::Pick3D(double ras[3])
{
  this->Internal->PickedDisplayNodeID = "";
  this->Internal->PickedSegmentID = "";

  vtkRenderer* ren = this->GetRenderer();
  if (!ren)
  {
    vtkErrorMacro("Pick3D: Unable to get renderer");
    return 0;
  }

  const std::vector<std::pair<vtkMRMLSegmentationDisplayNode*, vtkMRMLSegmentationDisplayPipeline3D*>> pipelines = this->Internal->GetPipelines();

  if (this->Internal->CellPicker->Pick3DPoint(ras, ren))
  {
    // Find first picked segmentation and segment from picker
    // Note: Getting the mesh using GetDataSet is not a good solution as the dataset is the first
    //   one that is picked and it may be of different type (volume, model, etc.)
    vtkProp3DCollection* props = this->Internal->CellPicker->GetProp3Ds();
    for (int propIndex = 0; propIndex < props->GetNumberOfItems() && this->Internal->PickedDisplayNodeID.empty(); ++propIndex)
    {
      vtkProp3D* pickedProp = vtkProp3D::SafeDownCast(props->GetItemAsObject(propIndex));
      if (!pickedProp)
      {
        continue;
      }
      for (const auto& displayNodeAndPipeline : pipelines)
      {
        std::string segmentID = displayNodeAndPipeline.second->GetSegmentIDForProp(pickedProp);
        if (!segmentID.empty())
        {
          this->Internal->PickedDisplayNodeID = displayNodeAndPipeline.first->GetID();
          this->Internal->PickedSegmentID = segmentID;
          break;
        }
      }
    }
  }
  if (this->Internal->PickedDisplayNodeID.empty())
  {
    // Segments shown as binary labelmap
    for (const auto& displayNodeAndPipeline : pipelines)
    {
      std::string segmentID = displayNodeAndPipeline.second->GetLabelmapSegmentIDAtPosition(ras);
      if (!segmentID.empty())
      {
        this->Internal->PickedDisplayNodeID = displayNodeAndPipeline.first->GetID();
        this->Internal->PickedSegmentID = segmentID;
        break;
      }
    }
  }

  return 1;
}

//---------------------------------------------------------------------------
const char* vtkMRMLSegmentationsDisplayableManager3D::GetPickedNodeID()
{
  return this->Internal->PickedDisplayNodeID.c_str();
}

//---------------------------------------------------------------------------
const char* vtkMRMLSegmentationsDisplayableManager3D::GetPickedSegmentID()
{
  return this->Internal->PickedSegmentID.c_str();
}
