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
#include "vtkMRMLSegmentationsDisplayableManager2D.h"

#include "vtkMRMLSegmentationDisplayPipeline2D.h"

// LayerDM includes
#include "vtkMRMLLayerDisplayableManager.h"

// MRML includes
#include <vtkMRMLDisplayableManagerGroup.h>
#include <vtkMRMLScene.h>
#include <vtkMRMLSliceNode.h>
#include <vtkMRMLSegmentationDisplayNode.h>
#include <vtkMRMLSegmentationNode.h>

// SegmentationCore includes
#include "vtkSegmentation.h"
#include "vtkOrientedImageData.h"

// VTK includes
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>

// STD includes
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

//---------------------------------------------------------------------------
vtkStandardNewMacro(vtkMRMLSegmentationsDisplayableManager2D);

namespace
{
/// All segmentations displayable managers of slice views.
/// It allows display pipelines to get the displayable manager of their view.
std::set<vtkMRMLSegmentationsDisplayableManager2D*>& DisplayableManagers()
{
  static std::set<vtkMRMLSegmentationsDisplayableManager2D*> displayableManagers;
  return displayableManagers;
}
} // namespace

//---------------------------------------------------------------------------
class vtkMRMLSegmentationsDisplayableManager2D::vtkInternal
{
public:
  vtkInternal(vtkMRMLSegmentationsDisplayableManager2D* external)
    : External(external)
  {
  }

  /// Get the pipeline that displays the segmentation in this view
  vtkMRMLSegmentationDisplayPipeline2D* GetPipeline(vtkMRMLNode* displayNode);

  /// Update display of a segmentation after custom segment renderers are changed
  void UpdateDisplay(const std::string& segmentationDisplayNodeID);

  struct CustomSegmentRendererType
  {
    std::string SegmentationDisplayNodeID;
    std::string SegmentID;
  };
  std::map<int, CustomSegmentRendererType> CustomSegmentRenderers;
  int SegmentRendererTagCounter{ 0 };

private:
  vtkMRMLSegmentationsDisplayableManager2D* External;
};

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D* vtkMRMLSegmentationsDisplayableManager2D::vtkInternal::GetPipeline(vtkMRMLNode* displayNode)
{
  vtkMRMLDisplayableManagerGroup* group = this->External->GetMRMLDisplayableManagerGroup();
  vtkMRMLLayerDisplayableManager* layerDisplayableManager =
    group ? vtkMRMLLayerDisplayableManager::SafeDownCast(group->GetDisplayableManagerByClassName("vtkMRMLLayerDisplayableManager")) : nullptr;
  if (!layerDisplayableManager || !displayNode)
  {
    return nullptr;
  }
  // The pipeline is owned by the layer displayable manager
  return vtkMRMLSegmentationDisplayPipeline2D::SafeDownCast(layerDisplayableManager->GetNodePipeline(displayNode));
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationsDisplayableManager2D::vtkInternal::UpdateDisplay(const std::string& segmentationDisplayNodeID)
{
  vtkMRMLScene* scene = this->External->GetMRMLScene();
  vtkMRMLSegmentationDisplayPipeline2D* pipeline = this->GetPipeline(scene ? scene->GetNodeByID(segmentationDisplayNodeID) : nullptr);
  if (pipeline)
  {
    pipeline->UpdateDisplay();
  }
}

//---------------------------------------------------------------------------
// vtkMRMLSegmentationsDisplayableManager2D methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationsDisplayableManager2D::vtkMRMLSegmentationsDisplayableManager2D()
{
  this->Internal = new vtkInternal(this);
  DisplayableManagers().insert(this);
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationsDisplayableManager2D::~vtkMRMLSegmentationsDisplayableManager2D()
{
  DisplayableManagers().erase(this);
  delete this->Internal;
  this->Internal = nullptr;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationsDisplayableManager2D::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "vtkMRMLSegmentationsDisplayableManager2D: " << this->GetClassName() << "\n";
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationsDisplayableManager2D* vtkMRMLSegmentationsDisplayableManager2D::GetDisplayableManagerForViewNode(vtkMRMLAbstractViewNode* viewNode)
{
  if (!viewNode)
  {
    return nullptr;
  }
  for (vtkMRMLSegmentationsDisplayableManager2D* displayableManager : DisplayableManagers())
  {
    if (displayableManager->GetMRMLSliceNode() == viewNode)
    {
      return displayableManager;
    }
  }
  return nullptr;
}

//---------------------------------------------------------------------------
std::string vtkMRMLSegmentationsDisplayableManager2D::GetDataProbeInfoStringForPosition(double xyz[3])
{
  std::string segmentsAtPositionInfoStr("");

  vtkMRMLScene* scene = this->GetMRMLScene();
  if (!scene || !this->GetMRMLSliceNode())
  {
    return "";
  }
  std::vector<vtkMRMLNode*> displayNodes;
  scene->GetNodesByClass("vtkMRMLSegmentationDisplayNode", displayNodes);
  if (displayNodes.empty())
  {
    return "";
  }

  // Convert from slice view XYZ to RAS coordinates
  double xyzw[4] = { xyz[0], xyz[1], xyz[2], 1.0 };
  double rasw[4] = { 0.0, 0.0, 0.0, 1.0 };
  this->GetMRMLSliceNode()->GetXYToRAS()->MultiplyPoint(xyzw, rasw);
  double ras[3] = { rasw[0], rasw[1], rasw[2] };

  bool firstSegmentationNode = true;
  for (vtkMRMLNode* node : displayNodes)
  {
    vtkMRMLSegmentationDisplayNode* displayNode = vtkMRMLSegmentationDisplayNode::SafeDownCast(node);
    if (!displayNode || !this->Internal->GetPipeline(displayNode))
    {
      continue;
    }

    vtkNew<vtkStringArray> segmentIDs;
    vtkSmartPointer<vtkDoubleArray> segmentValues;
    std::string shownRepresenatationName = displayNode->GetDisplayRepresentationName2D();
    if (shownRepresenatationName == vtkSegmentationConverter::GetSegmentationFractionalLabelmapRepresentationName())
    {
      segmentValues = vtkSmartPointer<vtkDoubleArray>::New();
    }
    this->GetVisibleSegmentsForPosition(ras, displayNode, segmentIDs.GetPointer(), segmentValues.GetPointer());

    if (segmentIDs->GetNumberOfValues() == 0)
    {
      continue;
    }

    vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode());
    if (!segmentationNode)
    {
      continue;
    }

    // Assemble info string for current segmentation
    if (firstSegmentationNode)
    {
      firstSegmentationNode = false;
    }
    else
    {
      segmentsAtPositionInfoStr.append(" "); // separate segmentations
    }
    segmentsAtPositionInfoStr.append("<b>" + std::string(segmentationNode->GetName()) + ":</b> ");
    std::string segmentsInfoStr;
    for (int segmentIdIndex = 0; segmentIdIndex < segmentIDs->GetNumberOfValues(); ++segmentIdIndex)
    {
      const char* segmentId = segmentIDs->GetValue(segmentIdIndex).c_str();
      vtkSegment* segment = segmentationNode->GetSegmentation()->GetSegment(segmentId);
      if (segment)
      {
        // Add color indicator
        double color[3] = { vtkSegment::SEGMENT_COLOR_INVALID[0], vtkSegment::SEGMENT_COLOR_INVALID[1], vtkSegment::SEGMENT_COLOR_INVALID[2] };
        displayNode->GetSegmentColor(segmentId, color);
        std::stringstream colorStream;
        colorStream << "#" << std::hex << std::setfill('0') << std::setw(2) << (int)(color[0] * 255.0) << std::setw(2) << (int)(color[1] * 255.0)
                    << std::setw(2) << (int)(color[2] * 255.0);
        segmentsInfoStr.append("<font color=\"" + colorStream.str() + "\">&#x25cf;</font>");

        segmentsInfoStr.append(segment->GetName() ? segment->GetName() : "");

        // If the segmentation representation is a fractional labelmap then display the fill percentage
        if (segmentValues.GetPointer() != nullptr)
        {
          // Get the minimum and maximum scalar values from the fractional labelmap (default to 0.0 and 1.0)
          vtkOrientedImageData* imageData = vtkOrientedImageData::SafeDownCast(segment->GetRepresentation(shownRepresenatationName));
          if (imageData)
          {
            vtkDoubleArray* scalarRange =
              vtkDoubleArray::SafeDownCast(imageData->GetFieldData()->GetAbstractArray(vtkSegmentationConverter::GetScalarRangeFieldName()));
            double minimumValue = 0.0;
            double maximumValue = 1.0;
            if (scalarRange && scalarRange->GetNumberOfValues() == 2)
            {
              minimumValue = scalarRange->GetValue(0);
              maximumValue = scalarRange->GetValue(1);
            }

            // Calculate the voxel fill percent based on the maximum and minimum values.
            double segmentVoxelFillPercent = 100 * (segmentValues->GetValue(segmentIdIndex) - minimumValue) / (maximumValue - minimumValue);
            std::stringstream percentStream;
            percentStream << " " << std::fixed << std::setprecision(1) << segmentVoxelFillPercent << "%";
            segmentsInfoStr.append(percentStream.str());
          }
        }

        segmentsInfoStr.append(" ");
      }
    }
    segmentsAtPositionInfoStr.append(segmentsInfoStr.substr(0, segmentsInfoStr.size() - 1));

  } // For each display node

  if (segmentsAtPositionInfoStr.empty())
  {
    return "";
  }
  return "S " + segmentsAtPositionInfoStr;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationsDisplayableManager2D::GetVisibleSegmentsForPosition(double ras[3],
                                                                             vtkMRMLSegmentationDisplayNode* displayNode,
                                                                             vtkStringArray* segmentIDs,
                                                                             vtkDoubleArray* segmentValues /*=nullptr*/)
{
  if (!segmentIDs)
  {
    return;
  }
  segmentIDs->Reset();
  if (segmentValues)
  {
    segmentValues->Reset();
  }
  vtkMRMLSegmentationDisplayPipeline2D* pipeline = this->Internal->GetPipeline(displayNode);
  if (!pipeline)
  {
    return;
  }
  pipeline->GetVisibleSegmentsForPosition(ras, segmentIDs, segmentValues);
}

//---------------------------------------------------------------------------
int vtkMRMLSegmentationsDisplayableManager2D::AddCustomSegmentRenderer(const std::string& displayNodeID, const std::string& segmentID)
{
  if (displayNodeID.empty())
  {
    vtkWarningMacro("vtkMRMLSegmentationsDisplayableManager2D::AddCustomSegmentRenderer failed: displayNodeID is empty");
    return 0;
  }
  if (segmentID.empty())
  {
    vtkWarningMacro("vtkMRMLSegmentationsDisplayableManager2D::AddCustomSegmentRenderer failed: segmentID is empty");
    return 0;
  }
  if (this->HasCustomSegmentRenderer(displayNodeID, segmentID))
  {
    vtkWarningMacro("vtkMRMLSegmentationsDisplayableManager2D::AddCustomSegmentRenderer failed: custom segment renderer is already set");
    return 0;
  }
  vtkInternal::CustomSegmentRendererType customRenderer;
  customRenderer.SegmentationDisplayNodeID = displayNodeID;
  customRenderer.SegmentID = segmentID;
  ++this->Internal->SegmentRendererTagCounter;
  this->Internal->CustomSegmentRenderers[this->Internal->SegmentRendererTagCounter] = customRenderer;
  this->Internal->UpdateDisplay(displayNodeID);
  return this->Internal->SegmentRendererTagCounter;
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationsDisplayableManager2D::RemoveCustomSegmentRenderer(int tag)
{
  auto foundCustomSegmentRenderer = this->Internal->CustomSegmentRenderers.find(tag);
  if (foundCustomSegmentRenderer == this->Internal->CustomSegmentRenderers.end())
  {
    vtkWarningMacro("vtkMRMLSegmentationsDisplayableManager2D::RemoveCustomSegmentRenderer failed: unknown tag (" << tag << ")");
    return false;
  }
  const std::string displayNodeID = foundCustomSegmentRenderer->second.SegmentationDisplayNodeID;
  this->Internal->CustomSegmentRenderers.erase(foundCustomSegmentRenderer);
  this->Internal->UpdateDisplay(displayNodeID);
  return true;
}

//---------------------------------------------------------------------------
int vtkMRMLSegmentationsDisplayableManager2D::GetCustomSegmentRendererTag(const std::string& segmentationDisplayNodeID, const std::string& segmentID)
{
  for (auto customDisplaySegmentIt : this->Internal->CustomSegmentRenderers)
  {
    if (customDisplaySegmentIt.second.SegmentationDisplayNodeID == segmentationDisplayNodeID && customDisplaySegmentIt.second.SegmentID == segmentID)
    {
      // found the custom renderer
      return customDisplaySegmentIt.first;
    }
  }
  // not found
  return 0;
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationsDisplayableManager2D::HasCustomSegmentRenderer(const std::string& segmentationDisplayNodeID, const std::string& segmentID)
{
  return this->GetCustomSegmentRendererTag(segmentationDisplayNodeID, segmentID) != 0;
}

//---------------------------------------------------------------------------
int vtkMRMLSegmentationsDisplayableManager2D::GetNumberOfCustomSegmentsRenderers()
{
  return this->Internal->CustomSegmentRenderers.size();
}

//---------------------------------------------------------------------------
int vtkMRMLSegmentationsDisplayableManager2D::GetCustomSegmentRendererTag(int index)
{
  if (index < 0 || index >= this->Internal->CustomSegmentRenderers.size())
  {
    return 0;
  }
  auto it = this->Internal->CustomSegmentRenderers.begin();
  std::advance(it, index);
  return it->first;
}

//---------------------------------------------------------------------------
std::string vtkMRMLSegmentationsDisplayableManager2D::GetCustomSegmentRendererSegmentationDisplayNodeID(int index)
{
  if (index < 0 || index >= this->Internal->CustomSegmentRenderers.size())
  {
    return "";
  }
  auto it = this->Internal->CustomSegmentRenderers.begin();
  std::advance(it, index);
  return it->second.SegmentationDisplayNodeID;
}

//---------------------------------------------------------------------------
std::string vtkMRMLSegmentationsDisplayableManager2D::GetCustomSegmentRendererSegmentID(int index)
{
  if (index < 0 || index >= this->Internal->CustomSegmentRenderers.size())
  {
    return "";
  }
  auto it = this->Internal->CustomSegmentRenderers.begin();
  std::advance(it, index);
  return it->second.SegmentID;
}
