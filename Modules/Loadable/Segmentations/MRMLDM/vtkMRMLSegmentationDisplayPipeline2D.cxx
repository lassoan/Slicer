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

#include "vtkMRMLSegmentationDisplayPipeline2D.h"

#include "vtkMRMLSegmentationsDisplayableManager2D.h"

// MRML includes
#include <vtkMRMLFolderDisplayNode.h>
#include <vtkMRMLScene.h>
#include <vtkMRMLSliceNode.h>
#include <vtkMRMLSegmentationDisplayNode.h>
#include <vtkMRMLSegmentationNode.h>
#include <vtkMRMLTransformNode.h>

// MRML logic includes
#include "vtkImageLabelOutline.h"

// SegmentationCore includes
#include "vtkSegmentation.h"
#include "vtkOrientedImageData.h"
#include "vtkOrientedImageDataResample.h"

// VTK includes
#include <vtkVersion.h> // must precede reference to VTK_MAJOR_VERSION
#include <vtkActor2D.h>
#include <vtkCellArray.h>
#include <vtkGeometryFilter.h>
#include <vtkPlaneCutter.h>
#include <vtkCleanPolyData.h>
#include <vtkContourTriangulator.h>
#include <vtkDataSetAttributes.h>
#include <vtkDoubleArray.h>
#include <vtkGeneralTransform.h>
#include <vtkImageMapper.h>
#include <vtkImageMapToRGBA.h>
#include <vtkImageThreshold.h>
#include <vtkImageReslice.h>
#include <vtkIntArray.h>
#include <vtkLookupTable.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPlane.h>
#include <vtkPointData.h>
#include <vtkPointLocator.h>
#include <vtkPolyDataMapper2D.h>
#include <vtkProperty2D.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkStripper.h>
#include <vtkTransform.h>
#include <vtkTransformPolyDataFilter.h>
#include <vtkTriangleFilter.h>

// STD includes
#include <algorithm>
#include <memory>
#include <set>
#include <map>
#include <sstream>

//---------------------------------------------------------------------------
vtkStandardNewMacro(vtkMRMLSegmentationDisplayPipeline2D);

namespace
{
//---------------------------------------------------------------------------
// Convert a linear transform that is almost exactly a permute transform
// to an exact permute transform.
// vtkImageReslice works about 10-20% faster if it reslices along an axis
// (transformation is just a permutation). However, vtkImageReslice
// checks for strict (floatValue!=0) to consider a matrix element zero.
// Here we set a small floatValue to 0 if it is several magnitudes
// (controlled by SUPPRESSION_FACTOR parameter) smaller than the
// maximum norm of the axis.
//----------------------------------------------------------------------------
void SnapToPermuteMatrix(vtkTransform* transform)
{
  const double SUPPRESSION_FACTOR = 1e-3;
  vtkHomogeneousTransform* linearTransform = vtkHomogeneousTransform::SafeDownCast(transform);
  if (!linearTransform)
  {
    // it is not a simple linear transform, so it cannot be snapped to a permute matrix
    return;
  }
  bool modified = false;
  vtkNew<vtkMatrix4x4> transformMatrix;
  linearTransform->GetMatrix(transformMatrix.GetPointer());
  for (int c = 0; c < 3; c++)
  {
    double absValues[3] = { fabs(transformMatrix->Element[0][c]), fabs(transformMatrix->Element[1][c]), fabs(transformMatrix->Element[2][c]) };
    double maxValue = std::max(absValues[0], std::max(absValues[1], absValues[2]));
    double zeroThreshold = SUPPRESSION_FACTOR * maxValue;
    for (int r = 0; r < 3; r++)
    {
      if (absValues[r] != 0 && absValues[r] < zeroThreshold)
      {
        transformMatrix->Element[r][c] = 0;
        modified = true;
      }
    }
  }
  if (modified)
  {
    transform->SetMatrix(transformMatrix.GetPointer());
  }
}
} // namespace

//---------------------------------------------------------------------------
class vtkMRMLSegmentationDisplayPipeline2D::vtkInternal
{
public:
  vtkInternal(vtkMRMLSegmentationDisplayPipeline2D* external);
  ~vtkInternal();

  struct Pipeline
  {
    Pipeline()
    {
      this->WorldToSliceTransform = vtkSmartPointer<vtkTransform>::New();
      this->NodeToWorldTransform = vtkSmartPointer<vtkGeneralTransform>::New();
      this->WorldToNodeTransform = vtkSmartPointer<vtkGeneralTransform>::New();

      this->SliceIntersectionUpdatedTime = 0;

      // Create poly data pipeline
      this->PolyDataOutlineActor = vtkSmartPointer<vtkActor2D>::New();
      this->PolyDataFillActor = vtkSmartPointer<vtkActor2D>::New();
      this->Cutter = vtkSmartPointer<vtkPlaneCutter>::New();
      this->ModelWarper = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
      this->Plane = vtkSmartPointer<vtkPlane>::New();
      this->Triangulator = vtkSmartPointer<vtkContourTriangulator>::New();

      // Set up poly data outline pipeline
      this->Cutter->SetInputConnection(this->ModelWarper->GetOutputPort());
      this->Cutter->SetPlane(this->Plane);
      this->Cutter->BuildTreeOff(); // the cutter crashes for complex geometries if build tree is enabled
      vtkSmartPointer<vtkTransformPolyDataFilter> polyDataOutlineTransformer = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
      vtkNew<vtkGeometryFilter> geometryFilter;
      geometryFilter->SetInputConnection(this->Cutter->GetOutputPort());
      polyDataOutlineTransformer->SetInputConnection(geometryFilter->GetOutputPort());
      polyDataOutlineTransformer->SetTransform(this->WorldToSliceTransform);
      vtkSmartPointer<vtkPolyDataMapper2D> polyDataOutlineMapper = vtkSmartPointer<vtkPolyDataMapper2D>::New();
      polyDataOutlineMapper->SetInputConnection(polyDataOutlineTransformer->GetOutputPort());
      polyDataOutlineMapper->ScalarVisibilityOff();
      this->PolyDataOutlineActor->SetMapper(polyDataOutlineMapper);
      this->PolyDataOutlineActor->SetVisibility(0);

      // Set up poly data fill pipeline
      vtkNew<vtkCleanPolyData> pointMerger;
      pointMerger->PointMergingOn();
      pointMerger->SetInputConnection(geometryFilter->GetOutputPort());
      this->Triangulator->SetInputConnection(pointMerger->GetOutputPort());
      vtkSmartPointer<vtkTransformPolyDataFilter> polyDataFillTransformer = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
      polyDataFillTransformer->SetInputConnection(this->Triangulator->GetOutputPort());
      polyDataFillTransformer->SetTransform(this->WorldToSliceTransform);
      vtkSmartPointer<vtkPolyDataMapper2D> polyDataFillMapper = vtkSmartPointer<vtkPolyDataMapper2D>::New();
      polyDataFillMapper->SetInputConnection(polyDataFillTransformer->GetOutputPort());
      polyDataFillMapper->ScalarVisibilityOff();
      this->PolyDataFillActor->SetMapper(polyDataFillMapper);
      this->PolyDataFillActor->SetVisibility(0);

      // Create image pipeline
      this->ImageOutlineActor = vtkSmartPointer<vtkActor2D>::New();
      this->ImageFillActor = vtkSmartPointer<vtkActor2D>::New();
      this->Reslice = vtkSmartPointer<vtkImageReslice>::New();
      this->SliceToImageTransform = vtkSmartPointer<vtkGeneralTransform>::New();
      this->LabelOutline = vtkSmartPointer<vtkImageLabelOutline>::New();
      this->LookupTableOutline = vtkSmartPointer<vtkLookupTable>::New();
      this->LookupTableFill = vtkSmartPointer<vtkLookupTable>::New();
      this->ImageThreshold = vtkSmartPointer<vtkImageThreshold>::New();

      // Set up image pipeline
      this->Reslice->SetBackgroundColor(0.0, 0.0, 0.0, 0.0);
      this->Reslice->AutoCropOutputOff();
      this->Reslice->SetOptimization(1);
      this->Reslice->SetOutputOrigin(0.0, 0.0, 0.0);
      this->Reslice->SetOutputSpacing(1.0, 1.0, 1.0);
      this->Reslice->SetOutputDimensionality(3);
      this->Reslice->GenerateStencilOutputOn();

      this->SliceToImageTransform->PostMultiply();

      this->ImageThreshold->SetInputConnection(this->Reslice->GetOutputPort());
      this->ImageThreshold->SetOutValue(1);
      this->ImageThreshold->SetInValue(0);

      // Image outline
      this->LabelOutline->SetInputConnection(this->Reslice->GetOutputPort());
      vtkSmartPointer<vtkImageMapToRGBA> outlineColorMapper = vtkSmartPointer<vtkImageMapToRGBA>::New();
      outlineColorMapper->SetInputConnection(this->LabelOutline->GetOutputPort());
      outlineColorMapper->SetOutputFormatToRGBA();
      outlineColorMapper->SetLookupTable(this->LookupTableOutline);
      vtkSmartPointer<vtkImageMapper> imageOutlineMapper = vtkSmartPointer<vtkImageMapper>::New();
      imageOutlineMapper->SetInputConnection(outlineColorMapper->GetOutputPort());
      imageOutlineMapper->SetColorWindow(255);
      imageOutlineMapper->SetColorLevel(127.5);
      this->ImageOutlineActor->SetMapper(imageOutlineMapper);
      this->ImageOutlineActor->SetVisibility(0);

      // Image fill
      vtkSmartPointer<vtkImageMapToRGBA> fillColorMapper = vtkSmartPointer<vtkImageMapToRGBA>::New();
      fillColorMapper->SetInputConnection(this->Reslice->GetOutputPort());
      fillColorMapper->SetOutputFormatToRGBA();
      fillColorMapper->SetLookupTable(this->LookupTableFill);
      vtkSmartPointer<vtkImageMapper> imageFillMapper = vtkSmartPointer<vtkImageMapper>::New();
      imageFillMapper->SetInputConnection(fillColorMapper->GetOutputPort());
      imageFillMapper->SetColorWindow(255);
      imageFillMapper->SetColorLevel(127.5);
      this->ImageFillActor->SetMapper(imageFillMapper);
      this->ImageFillActor->SetVisibility(0);
    }

    vtkSmartPointer<vtkTransform> WorldToSliceTransform;
    vtkSmartPointer<vtkGeneralTransform> NodeToWorldTransform;
    vtkSmartPointer<vtkGeneralTransform> WorldToNodeTransform;

    vtkSmartPointer<vtkActor2D> PolyDataOutlineActor;
    vtkSmartPointer<vtkActor2D> PolyDataFillActor;
    vtkSmartPointer<vtkTransformPolyDataFilter> ModelWarper;
    vtkSmartPointer<vtkPlane> Plane;
    vtkSmartPointer<vtkPlaneCutter> Cutter;
    vtkSmartPointer<vtkContourTriangulator> Triangulator;

    vtkSmartPointer<vtkActor2D> ImageOutlineActor;
    vtkSmartPointer<vtkActor2D> ImageFillActor;
    vtkSmartPointer<vtkImageReslice> Reslice;
    vtkSmartPointer<vtkGeneralTransform> SliceToImageTransform;
    vtkSmartPointer<vtkImageLabelOutline> LabelOutline;
    vtkSmartPointer<vtkLookupTable> LookupTableOutline;
    vtkSmartPointer<vtkLookupTable> LookupTableFill;
    vtkSmartPointer<vtkImageThreshold> ImageThreshold;

    vtkMTimeType SliceIntersectionUpdatedTime;
  };

  typedef std::map<vtkSmartPointer<vtkDataObject>, Pipeline*> PipelineMapType; // first: representation object; second: display pipeline
  PipelineMapType Pipelines;

  // Transforms
  void UpdateDisplayableTransforms(vtkMRMLSegmentationNode* node);
  void GetNodeTransformToWorld(vtkMRMLTransformableNode* node, vtkGeneralTransform* transformToWorld, vtkGeneralTransform* transformFromWorld);

  // Slice node
  void UpdateSliceXYToRAS();
  void SetSlicePlaneFromMatrix(vtkMatrix4x4* matrix, vtkPlane* plane);

  // Segment pipelines
  Pipeline* CreateSegmentPipeline();
  void DeleteSegmentPipeline(Pipeline* pipeline);
  void RemoveAllSegmentPipelines();
  void HideAllSegmentPipelines();
  bool UpdateSegmentPipelines(vtkMRMLSegmentationDisplayNode*, PipelineMapType&);
  void UpdateDisplayNodePipeline(vtkMRMLSegmentationDisplayNode*, PipelineMapType&);

  // Helper functions
  bool IsVisible(vtkMRMLSegmentationDisplayNode* displayNode);
  bool HasCustomSegmentRenderer(vtkMRMLSegmentationDisplayNode* displayNode, const std::string& segmentID);
  bool IsSegmentVisibleInCurrentSlice(vtkMRMLSegmentationDisplayNode* displayNode, Pipeline* pipeline, const std::string& segmentID);

private:
  vtkSmartPointer<vtkMatrix4x4> SliceXYToRAS;
  vtkMRMLSegmentationDisplayPipeline2D* External;

  bool SmoothFractionalLabelMapBorder;
  vtkIdType DefaultFractionalInterpolationType;
};

//---------------------------------------------------------------------------
// vtkInternal methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::vtkInternal(vtkMRMLSegmentationDisplayPipeline2D* external)
  : External(external)
{
  this->SliceXYToRAS = vtkSmartPointer<vtkMatrix4x4>::New();
  this->SliceXYToRAS->Identity();

  this->SmoothFractionalLabelMapBorder = false;
  this->DefaultFractionalInterpolationType = VTK_LINEAR_INTERPOLATION;
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::~vtkInternal()
{
  this->RemoveAllSegmentPipelines();
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::IsVisible(vtkMRMLSegmentationDisplayNode* displayNode)
{
  return displayNode                                                                      //
         && displayNode->GetVisibility(this->External->GetViewNode()->GetID())       //
         && (displayNode->GetVisibility2DOutline() || displayNode->GetVisibility2DFill()) //
         && (displayNode->GetOpacity2DOutline() > 0 || displayNode->GetOpacity2DFill() > 0);
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::HasCustomSegmentRenderer(vtkMRMLSegmentationDisplayNode* displayNode, const std::string& segmentID)
{
  // Custom segment renderers are registered in the displayable manager of the view
  vtkMRMLSegmentationsDisplayableManager2D* displayableManager =
    vtkMRMLSegmentationsDisplayableManager2D::GetDisplayableManagerForViewNode(this->External->GetViewNode());
  return displayableManager && displayNode->GetID() && displayableManager->HasCustomSegmentRenderer(displayNode->GetID(), segmentID);
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::UpdateSliceXYToRAS()
{
  vtkMRMLSliceNode* sliceNode = vtkMRMLSliceNode::SafeDownCast(this->External->GetViewNode());
  if (!sliceNode)
  {
    return;
  }
  // Modified time of the matrix is used for detecting if the slice intersection needs to be recomputed,
  // therefore only modify it if it is changed.
  vtkMatrix4x4* xyToRAS = sliceNode->GetXYToRAS();
  for (int row = 0; row < 4; ++row)
  {
    for (int column = 0; column < 4; ++column)
    {
      if (xyToRAS->GetElement(row, column) != this->SliceXYToRAS->GetElement(row, column))
      {
        this->SliceXYToRAS->DeepCopy(xyToRAS);
        return;
      }
    }
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::SetSlicePlaneFromMatrix(vtkMatrix4x4* sliceMatrix, vtkPlane* plane)
{
  double normal[3] = { 0.0, 0.0, 0.0 };
  double origin[3] = { 0.0, 0.0, 0.0 };

  // +/-1: orientation of the normal
  const int planeOrientation = 1;
  for (int i = 0; i < 3; i++)
  {
    normal[i] = planeOrientation * sliceMatrix->GetElement(i, 2);
    origin[i] = sliceMatrix->GetElement(i, 3);
  }

  vtkMath::Normalize(normal);
  plane->SetNormal(normal);
  plane->SetOrigin(origin);
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::GetNodeTransformToWorld(vtkMRMLTransformableNode* node,
                                                                                    vtkGeneralTransform* transformToWorld,
                                                                                    vtkGeneralTransform* transformFromWorld)
{
  if (!node || !transformToWorld)
  {
    return;
  }

  vtkMRMLTransformNode* tnode = node->GetParentTransformNode();

  transformToWorld->Identity();
  transformFromWorld->Identity();
  if (tnode)
  {
    tnode->GetTransformToWorld(transformToWorld);
    // Need inverse of the transform for image resampling
    tnode->GetTransformFromWorld(transformFromWorld);
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::UpdateDisplayableTransforms(vtkMRMLSegmentationNode* segmentationNode)
{
  for (PipelineMapType::iterator pipelineIt = this->Pipelines.begin(); pipelineIt != this->Pipelines.end(); ++pipelineIt)
  {
    Pipeline* currentPipeline = pipelineIt->second;
    currentPipeline->SliceIntersectionUpdatedTime = 0; // Trigger slice intersection recomputation
    this->GetNodeTransformToWorld(segmentationNode, currentPipeline->NodeToWorldTransform, currentPipeline->WorldToNodeTransform);
  }
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::Pipeline* vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::CreateSegmentPipeline()
{
  Pipeline* pipeline = new Pipeline();
  this->External->AddProp(pipeline->PolyDataOutlineActor);
  this->External->AddProp(pipeline->PolyDataFillActor);
  this->External->AddProp(pipeline->ImageOutlineActor);
  this->External->AddProp(pipeline->ImageFillActor);
  return pipeline;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::DeleteSegmentPipeline(Pipeline* pipeline)
{
  this->External->RemoveProp(pipeline->PolyDataOutlineActor);
  this->External->RemoveProp(pipeline->PolyDataFillActor);
  this->External->RemoveProp(pipeline->ImageOutlineActor);
  this->External->RemoveProp(pipeline->ImageFillActor);
  delete pipeline;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::RemoveAllSegmentPipelines()
{
  for (PipelineMapType::iterator pipelineIt = this->Pipelines.begin(); pipelineIt != this->Pipelines.end(); ++pipelineIt)
  {
    this->DeleteSegmentPipeline(pipelineIt->second);
  }
  this->Pipelines.clear();
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::HideAllSegmentPipelines()
{
  for (PipelineMapType::iterator pipelineIt = this->Pipelines.begin(); pipelineIt != this->Pipelines.end(); ++pipelineIt)
  {
    pipelineIt->second->PolyDataOutlineActor->SetVisibility(false);
    pipelineIt->second->PolyDataFillActor->SetVisibility(false);
    pipelineIt->second->ImageOutlineActor->SetVisibility(false);
    pipelineIt->second->ImageFillActor->SetVisibility(false);
  }
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::UpdateSegmentPipelines(vtkMRMLSegmentationDisplayNode* displayNode, PipelineMapType& pipelines)
{
  // Get segmentation
  vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode());
  if (!segmentationNode)
  {
    return false;
  }
  vtkSegmentation* segmentation = segmentationNode->GetSegmentation();
  if (!segmentation)
  {
    return false;
  }

  bool requestTransformUpdate = false;
  // Make sure each segment has a pipeline
  std::vector<std::string> segmentIDs;
  segmentation->GetSegmentIDs(segmentIDs);
  for (std::vector<std::string>::const_iterator segmentIdIt = segmentIDs.begin(); segmentIdIt != segmentIDs.end(); ++segmentIdIt)
  {
    vtkSegment* segment = segmentation->GetSegment(*segmentIdIt);
    vtkDataObject* representationObject = segment->GetRepresentation(displayNode->GetDisplayRepresentationName2D());

    // If segment does not have a pipeline, create one
    if (representationObject && pipelines.find(representationObject) == pipelines.end())
    {
      pipelines[representationObject] = this->CreateSegmentPipeline();
      requestTransformUpdate = true;
    }
  }

  // Make sure each pipeline belongs to an existing segment
  PipelineMapType::iterator pipelineIt = pipelines.begin();
  while (pipelineIt != pipelines.end())
  {
    Pipeline* pipeline = pipelineIt->second;
    vtkDataObject* dataObject = pipelineIt->first;
    bool displayObjectInSegment = false;
    for (int i = 0; i < segmentation->GetNumberOfSegments(); ++i)
    {
      vtkSegment* segment = segmentation->GetNthSegment(i);
      std::string displayRepresentation = displayNode->GetDisplayRepresentationName2D();
      vtkDataObject* displayObject = segment->GetRepresentation(displayRepresentation);
      if (dataObject && displayObject == dataObject)
      {
        displayObjectInSegment = true;
        break;
      }
    }

    if (!displayObjectInSegment)
    {
      PipelineMapType::iterator erasedIt = pipelineIt;
      ++pipelineIt;
      pipelines.erase(erasedIt);
      this->DeleteSegmentPipeline(pipeline);
    }
    else
    {
      ++pipelineIt;
    }
  }

  // Cached transforms need to be updated if a pipeline is created
  return requestTransformUpdate;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::UpdateDisplayNodePipeline(vtkMRMLSegmentationDisplayNode* displayNode, PipelineMapType& pipelines)
{
  // Sets visibility, set pipeline polydata input, update color calculate and set pipeline segments.
  if (!displayNode)
  {
    return;
  }
  bool displayNodeVisible = this->IsVisible(displayNode);

  // Get display node from hierarchy that applies display properties on branch
  vtkMRMLDisplayableNode* displayableNode = displayNode->GetDisplayableNode();
  vtkMRMLDisplayNode* overrideHierarchyDisplayNode = vtkMRMLFolderDisplayNode::GetOverridingHierarchyDisplayNode(displayableNode);
  vtkMRMLDisplayNode* genericDisplayNode = displayNode;

  // Use hierarchy display node if any, and if overriding is allowed for the current display node.
  // If override is explicitly disabled, then do not apply hierarchy visibility or opacity either.
  bool hierarchyVisibility = true;
  double hierarchyOpacity = 1.0;
  if (displayNode->GetFolderDisplayOverrideAllowed())
  {
    if (overrideHierarchyDisplayNode)
    {
      genericDisplayNode = overrideHierarchyDisplayNode;
    }

    // Get visibility and opacity defined by the hierarchy.
    // These two properties are influenced by the hierarchy regardless the fact whether there is override
    // or not. Visibility of items defined by hierarchy is off if any of the ancestors is explicitly hidden,
    // and the opacity is the product of the ancestors' opacities.
    // However, this does not apply on display nodes that do not allow overrides (FolderDisplayOverrideAllowed)
    hierarchyVisibility = vtkMRMLFolderDisplayNode::GetHierarchyVisibility(displayableNode);
    hierarchyOpacity = vtkMRMLFolderDisplayNode::GetHierarchyOpacity(displayableNode);
  }

  // Determine which representation to show
  std::string shownRepresenatationName = displayNode->GetDisplayRepresentationName2D();
  if (shownRepresenatationName.empty())
  {
    // Hide segmentation if there is no 2D representation to show
    for (PipelineMapType::iterator pipelineIt = pipelines.begin(); pipelineIt != pipelines.end(); ++pipelineIt)
    {
      pipelineIt->second->PolyDataOutlineActor->SetVisibility(false);
      pipelineIt->second->PolyDataFillActor->SetVisibility(false);
      pipelineIt->second->ImageOutlineActor->SetVisibility(false);
      pipelineIt->second->ImageFillActor->SetVisibility(false);
    }
    return;
  }

  // Get segmentation
  vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayableNode);
  if (!segmentationNode)
  {
    return;
  }
  vtkSegmentation* segmentation = segmentationNode->GetSegmentation();
  if (!segmentation)
  {
    return;
  }
  // Make sure the requested representation exists
  if (!segmentation->CreateRepresentation(shownRepresenatationName))
  {
    return;
  }

  // For all pipelines (pipeline per segment)
  for (PipelineMapType::iterator pipelineIt = pipelines.begin(); pipelineIt != pipelines.end(); ++pipelineIt)
  {
    Pipeline* pipeline = pipelineIt->second;

    vtkDataObject* dataObject = pipelineIt->first;
    std::vector<std::string> sharedSegmentIds = segmentation->GetSegmentIDsForDataObject(dataObject, displayNode->GetDisplayRepresentationName2D());

    // Get representation to display
    vtkPolyData* polyData = vtkPolyData::SafeDownCast(dataObject);
    vtkOrientedImageData* imageData = vtkOrientedImageData::SafeDownCast(dataObject);
    if (imageData)
    {
      int* imageExtent = imageData->GetExtent();
      if (imageExtent[0] > imageExtent[1] || imageExtent[2] > imageExtent[3] || imageExtent[4] > imageExtent[5])
      {
        // empty image
        imageData = nullptr;
      }
    }

    bool pipelineVisiblity = false;
    for (std::string segmentId : sharedSegmentIds)
    {
      pipelineVisiblity |= this->IsSegmentVisibleInCurrentSlice(displayNode, pipeline, segmentId);
    }

    if (!pipelineVisiblity)
    {
      pipeline->PolyDataOutlineActor->SetVisibility(false);
      pipeline->PolyDataFillActor->SetVisibility(false);
      pipeline->ImageOutlineActor->SetVisibility(false);
      pipeline->ImageFillActor->SetVisibility(false);
      continue;
    }

    // If shown representation is poly data
    if (polyData)
    {
      // Get visibility
      std::string segmentID = sharedSegmentIds[0];

      vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
      displayNode->GetSegmentDisplayProperties(segmentID, properties);

      bool segmentCustomDisplay = this->HasCustomSegmentRenderer(displayNode, segmentID);

      double outlineOpacity = hierarchyOpacity * properties.Opacity2DOutline * displayNode->GetOpacity2DOutline() * genericDisplayNode->GetOpacity();
      bool segmentOutlineVisible = (!segmentCustomDisplay) && hierarchyVisibility && displayNodeVisible && properties.Visible && //
                                   properties.Visible2DOutline && displayNode->GetVisibility2DOutline() && (outlineOpacity > 0.0);
      double fillOpacity = hierarchyOpacity * properties.Opacity2DFill * displayNode->GetOpacity2DFill() * genericDisplayNode->GetOpacity();
      bool segmentFillVisible = (!segmentCustomDisplay) && hierarchyVisibility && displayNodeVisible && properties.Visible && //
                                properties.Visible2DFill && displayNode->GetVisibility2DFill() && (fillOpacity > 0.0);

      // Turn off image visibility when showing poly data
      pipeline->ImageOutlineActor->SetVisibility(false);
      pipeline->ImageFillActor->SetVisibility(false);

      if ((!segmentOutlineVisible && !segmentFillVisible) || (!polyData || polyData->GetNumberOfPoints() == 0))
      {
        pipeline->PolyDataOutlineActor->SetVisibility(false);
        pipeline->PolyDataFillActor->SetVisibility(false);
        pipeline->ImageOutlineActor->SetVisibility(false);
        pipeline->ImageFillActor->SetVisibility(false);
        continue;
      }

      // Only update slice intersection if it has changed
      if (pipeline->SliceIntersectionUpdatedTime < polyData->GetMTime() //
          || pipeline->SliceIntersectionUpdatedTime < this->SliceXYToRAS->GetMTime())
      {
        pipeline->ModelWarper->SetInputData(polyData);
        pipeline->ModelWarper->SetTransform(pipeline->NodeToWorldTransform);

        // Set Plane transform
        this->SetSlicePlaneFromMatrix(this->SliceXYToRAS, pipeline->Plane);
        pipeline->Plane->Modified();

        // Set PolyData transform
        vtkNew<vtkMatrix4x4> rasToSliceXY;
        vtkMatrix4x4::Invert(this->SliceXYToRAS, rasToSliceXY.GetPointer());
        pipeline->WorldToSliceTransform->SetMatrix(rasToSliceXY.GetPointer());

        if (segmentFillVisible)
        {
          // Save time of slice intersection update
          pipeline->SliceIntersectionUpdatedTime =
            (polyData->GetMTime() > this->SliceXYToRAS->GetMTime() ? polyData->GetMTime() : this->SliceXYToRAS->GetMTime());
        }
      }

      // Get displayed color (if no override is defined then use the color from the segment)
      double color[3] = { vtkSegment::SEGMENT_COLOR_INVALID[0], vtkSegment::SEGMENT_COLOR_INVALID[1], vtkSegment::SEGMENT_COLOR_INVALID[2] };
      if (overrideHierarchyDisplayNode)
      {
        overrideHierarchyDisplayNode->GetColor(color);
      }
      else
      {
        displayNode->GetSegmentColor(segmentID, color);
      }

      // Update pipeline actors
      pipeline->PolyDataOutlineActor->SetVisibility(segmentOutlineVisible);
      pipeline->PolyDataOutlineActor->GetProperty()->SetColor(color);
      pipeline->PolyDataOutlineActor->GetProperty()->SetOpacity(outlineOpacity);
      pipeline->PolyDataOutlineActor->GetProperty()->SetLineWidth(genericDisplayNode->GetSliceIntersectionThickness());
      // Representation may be point-based (e.g. RT planar contours), so set point size as well from the same setting.
      pipeline->PolyDataOutlineActor->GetProperty()->SetPointSize(genericDisplayNode->GetSliceIntersectionThickness());
      pipeline->PolyDataOutlineActor->SetPosition(0, 0);
      pipeline->PolyDataFillActor->SetVisibility(segmentFillVisible);
      pipeline->PolyDataFillActor->GetProperty()->SetColor(color[0], color[1], color[2]);
      pipeline->PolyDataFillActor->GetProperty()->SetOpacity(fillOpacity);
      pipeline->PolyDataFillActor->SetPosition(0, 0);
    }
    // If shown representation is image data
    else if (imageData)
    {
      // Turn off poly data visibility when showing image
      pipeline->PolyDataOutlineActor->SetVisibility(false);
      pipeline->PolyDataFillActor->SetVisibility(false);

      bool outlineVisible = false;
      bool fillVisible = false;
      for (std::string segmentId : sharedSegmentIds)
      {
        vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
        displayNode->GetSegmentDisplayProperties(segmentId, properties);

        bool segmentCustomDisplay = this->HasCustomSegmentRenderer(displayNode, segmentId);

        double outlineOpacity = properties.Opacity2DOutline * displayNode->GetOpacity2DOutline() * displayNode->GetOpacity();
        outlineVisible |= (!segmentCustomDisplay) && displayNodeVisible && properties.Visible //
                          && properties.Visible2DOutline && displayNode->GetVisibility2DOutline() && (outlineOpacity > 0.0);

        double fillOpacity = properties.Opacity2DFill * displayNode->GetOpacity2DFill() * displayNode->GetOpacity();
        fillVisible |= (!segmentCustomDisplay) && displayNodeVisible && properties.Visible //
                       && properties.Visible2DFill && displayNode->GetVisibility2DFill() && (fillOpacity > 0.0);

        if (outlineVisible && fillVisible)
        {
          break;
        }
      }

      // Update pipeline actors
      pipeline->ImageOutlineActor->SetVisibility(outlineVisible);
      pipeline->ImageOutlineActor->SetPosition(0, 0);
      pipeline->ImageFillActor->SetVisibility(fillVisible);
      pipeline->ImageFillActor->SetPosition(0, 0);

      if (!outlineVisible && !fillVisible)
      {
        continue;
      }

      // Set outline properties and turn it off if not shown
      if (outlineVisible)
      {
        pipeline->LabelOutline->SetOutline(genericDisplayNode->GetSliceIntersectionThickness());
      }
      else
      {
        pipeline->LabelOutline->SetInputConnection(nullptr);
      }

      // Set the range of the scalars in the image data from the ScalarRange field if it exists
      // Default to the scalar range of 0.0 to 1.0 otherwise
      double minimumValue = 0.0;
      double maximumValue = 1.0;
      vtkDoubleArray* scalarRange =
        vtkDoubleArray::SafeDownCast(imageData->GetFieldData()->GetAbstractArray(vtkSegmentationConverter::GetScalarRangeFieldName()));
      if (scalarRange && scalarRange->GetNumberOfValues() == 2)
      {
        minimumValue = scalarRange->GetValue(0);
        maximumValue = scalarRange->GetValue(1);
      }

      // Set segment color
      int minLabelmapValue = 0;
      int maxLabelmapValue = 0;

      for (std::string segmentId : sharedSegmentIds)
      {
        vtkSegment* segment = segmentation->GetSegment(segmentId);
        int labelmapValue = segment->GetLabelValue();
        minLabelmapValue = std::min(minLabelmapValue, labelmapValue);
        maxLabelmapValue = std::max(maxLabelmapValue, labelmapValue);
      }

      if (displayNode->GetDisplayRepresentationName2D() == vtkSegmentationConverter::GetFractionalLabelmapRepresentationName())
      {
        pipeline->LookupTableFill->SetNumberOfTableValues(maximumValue - minimumValue + 1);
        pipeline->LookupTableFill->SetTableRange(minimumValue, maximumValue);
      }
      else
      {
        int numberOfValues = maxLabelmapValue - minLabelmapValue + 1;
        pipeline->LookupTableOutline->SetNumberOfTableValues(numberOfValues);
        pipeline->LookupTableOutline->SetRange(minLabelmapValue, maxLabelmapValue);
        pipeline->LookupTableOutline->IndexedLookupOff();
        pipeline->LookupTableOutline->Build();

        pipeline->LookupTableFill->SetNumberOfTableValues(numberOfValues);
        pipeline->LookupTableFill->SetRange(minLabelmapValue, maxLabelmapValue);
        pipeline->LookupTableFill->IndexedLookupOff();
        pipeline->LookupTableFill->Build();

        int index = pipeline->LookupTableOutline->GetIndex(0.0);
        pipeline->LookupTableOutline->SetTableValue(index, 0, 0, 0, 0);
        index = pipeline->LookupTableFill->GetIndex(0.0);
        pipeline->LookupTableFill->SetTableValue(index, 0, 0, 0, 0);
      }

      for (std::string segmentId : sharedSegmentIds)
      {
        vtkSegment* segment = segmentation->GetSegment(segmentId);
        int labelmapValue = segment->GetLabelValue();

        // Get visibility
        vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
        displayNode->GetSegmentDisplayProperties(segmentId, properties);

        bool segmentCustomDisplay = this->HasCustomSegmentRenderer(displayNode, segmentId);

        double outlineOpacity = hierarchyOpacity * properties.Opacity2DOutline * displayNode->GetOpacity2DOutline() * genericDisplayNode->GetOpacity();
        bool segmentOutlineVisible = (!segmentCustomDisplay) && displayNodeVisible && properties.Visible //
                                     && properties.Visible2DOutline && displayNode->GetVisibility2DOutline() && (outlineOpacity > 0.0);
        if (!segmentOutlineVisible)
        {
          outlineOpacity = 0.0;
        }

        double fillOpacity = hierarchyOpacity * properties.Opacity2DFill * displayNode->GetOpacity2DFill() * genericDisplayNode->GetOpacity();
        bool segmentFillVisible = (!segmentCustomDisplay) && displayNodeVisible && properties.Visible //
                                  && properties.Visible2DFill && displayNode->GetVisibility2DFill() && (fillOpacity > 0.0);
        if (!segmentFillVisible)
        {
          fillOpacity = 0.0;
        }

        // Get displayed color (if no override is defined then use the color from the segment)
        double color[4] = { vtkSegment::SEGMENT_COLOR_INVALID[0], vtkSegment::SEGMENT_COLOR_INVALID[1], vtkSegment::SEGMENT_COLOR_INVALID[2], 1.0 };
        if (overrideHierarchyDisplayNode)
        {
          overrideHierarchyDisplayNode->GetColor(color);
        }
        else
        {
          displayNode->GetSegmentColor(segmentId, color);
        }

        if (displayNode->GetDisplayRepresentationName2D() == vtkSegmentationConverter::GetFractionalLabelmapRepresentationName())
        {
          pipeline->LookupTableFill->SetRampToLinear();
          if (!this->SmoothFractionalLabelMapBorder)
          {
            pipeline->LookupTableFill->SetNumberOfTableValues(2);
          }
          else
          {
            pipeline->LookupTableFill->SetNumberOfTableValues(maximumValue - minimumValue + 1);
          }
          double hsv[3] = { 0, 0, 0 };
          vtkMath::RGBToHSV(color, hsv);
          pipeline->LookupTableFill->SetHueRange(hsv[0], hsv[0]);
          pipeline->LookupTableFill->SetSaturationRange(hsv[1], hsv[1]);
          pipeline->LookupTableFill->SetValueRange(hsv[2], hsv[2]);
          pipeline->LookupTableFill->SetAlphaRange(0.0, fillOpacity);
          pipeline->LookupTableFill->SetTableRange(minimumValue, maximumValue);
          pipeline->LookupTableFill->ForceBuild();

          pipeline->LookupTableOutline->SetTableValue(0, color[0], color[1], color[2], 0.0);
          pipeline->LookupTableOutline->SetTableValue(1, color[0], color[1], color[2], outlineOpacity);
          pipeline->LookupTableOutline->SetNumberOfTableValues(2);
          pipeline->LookupTableOutline->SetTableRange(0, 1);
        }
        else
        {
          int index = pipeline->LookupTableFill->GetIndex(labelmapValue);
          pipeline->LookupTableOutline->SetTableValue(index, color[0], color[1], color[2], outlineOpacity);
          index = pipeline->LookupTableFill->GetIndex(labelmapValue);
          pipeline->LookupTableFill->SetTableValue(index, color[0], color[1], color[2], fillOpacity);
        }
      }
      pipeline->Reslice->SetBackgroundLevel(minimumValue);

      // Calculate image IJK to world RAS transform
      pipeline->SliceToImageTransform->Identity();
      pipeline->SliceToImageTransform->Concatenate(this->SliceXYToRAS);
      pipeline->SliceToImageTransform->Concatenate(pipeline->WorldToNodeTransform);
      vtkSmartPointer<vtkMatrix4x4> worldToImageMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
      imageData->GetWorldToImageMatrix(worldToImageMatrix);
      pipeline->SliceToImageTransform->Concatenate(worldToImageMatrix);

      // Create temporary copy of the segment image with default origin and spacing
      vtkSmartPointer<vtkImageData> identityImageData = vtkSmartPointer<vtkImageData>::New();
      identityImageData->ShallowCopy(imageData);
      identityImageData->SetOrigin(0.0, 0.0, 0.0);
      identityImageData->SetSpacing(1.0, 1.0, 1.0);

      // Set Reslice transform
      // vtkImageReslice works faster if the input is a linear transform, so try to convert it
      // to a linear transform.
      // Also attempt to make it a permute transform, as it makes reslicing even faster.
      vtkSmartPointer<vtkTransform> linearSliceToImageTransform = vtkSmartPointer<vtkTransform>::New();
      if (vtkMRMLTransformNode::IsGeneralTransformLinear(pipeline->SliceToImageTransform, linearSliceToImageTransform))
      {
        SnapToPermuteMatrix(linearSliceToImageTransform);
        pipeline->Reslice->SetResliceTransform(linearSliceToImageTransform);
      }
      else
      {
        pipeline->Reslice->SetResliceTransform(pipeline->SliceToImageTransform);
      }

      // Set the interpolation mode from the InterpolationType field if it exists
      // Default to nearest neighbor interpolation otherwise
      pipeline->Reslice->SetInterpolationModeToNearestNeighbor();
      vtkIntArray* interpolationType =
        vtkIntArray::SafeDownCast(imageData->GetFieldData()->GetAbstractArray(vtkSegmentationConverter::GetInterpolationTypeFieldName()));
      if (interpolationType && interpolationType->GetNumberOfValues() == 1)
      {
        pipeline->Reslice->SetInterpolationMode(interpolationType->GetValue(0));
      }
      else if (scalarRange && scalarRange->GetNumberOfValues() == 2)
      {
        pipeline->Reslice->SetInterpolationMode(this->DefaultFractionalInterpolationType);
      }

      pipeline->Reslice->SetInputData(identityImageData);

      int dimensions[3] = { 0, 0, 0 };
      vtkMRMLSliceNode* sliceNode = vtkMRMLSliceNode::SafeDownCast(this->External->GetViewNode());
      if (sliceNode)
      {
        sliceNode->GetDimensions(dimensions);
      }
      int sliceOutputExtent[6] = { 0, dimensions[0] - 1, 0, dimensions[1] - 1, 0, dimensions[2] - 1 };
      pipeline->Reslice->SetOutputExtent(sliceOutputExtent);

      // Smooth the border of fractional labelmaps
      pipeline->LabelOutline->SetInputConnection(pipeline->Reslice->GetOutputPort());
      pipeline->ImageFillActor->GetMapper()->GetInputAlgorithm()->SetInputConnection(pipeline->Reslice->GetOutputPort());
      if (shownRepresenatationName == vtkSegmentationConverter::GetSegmentationFractionalLabelmapRepresentationName())
      {
        // If ThresholdValue is not specified, then do not perform thresholding
        vtkDoubleArray* thresholdValue =
          vtkDoubleArray::SafeDownCast(imageData->GetFieldData()->GetAbstractArray(vtkSegmentationConverter::GetThresholdValueFieldName()));
        if (thresholdValue && thresholdValue->GetNumberOfValues() == 1)
        {
          if (!this->SmoothFractionalLabelMapBorder && thresholdValue && thresholdValue->GetNumberOfValues() == 1)
          {
            pipeline->ImageFillActor->GetMapper()->GetInputAlgorithm()->SetInputConnection(pipeline->ImageThreshold->GetOutputPort());
          }
          pipeline->ImageThreshold->ThresholdByLower(thresholdValue->GetValue(0));
          pipeline->LabelOutline->SetInputConnection(pipeline->ImageThreshold->GetOutputPort());
        }
      }
    }
    else
    {
      // Display representation object is not available.
      pipeline->PolyDataOutlineActor->SetVisibility(false);
      pipeline->PolyDataFillActor->SetVisibility(false);
      pipeline->ImageOutlineActor->SetVisibility(false);
      pipeline->ImageFillActor->SetVisibility(false);
      continue;
    }
  }
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationDisplayPipeline2D::vtkInternal::IsSegmentVisibleInCurrentSlice(vtkMRMLSegmentationDisplayNode* displayNode,
                                                                                           Pipeline* pipeline,
                                                                                           const std::string& segmentID)
{
  vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode());
  if (!segmentationNode)
  {
    return false;
  }
  vtkSegmentation* segmentation = segmentationNode->GetSegmentation();
  if (!segmentation)
  {
    return false;
  }

  double segmentBounds_Segment[6] = { 0 };
  vtkSegment* segment = segmentation->GetSegment(segmentID);
  if (!segment)
  {
    return false;
  }

  if (displayNode->GetDisplayRepresentationName2D() == vtkSegmentationConverter::GetClosedSurfaceRepresentationName())
  {
    vtkPolyData* polyData = vtkPolyData::SafeDownCast(segment->GetRepresentation(displayNode->GetDisplayRepresentationName2D()));
    if (!polyData)
    {
      return false;
    }
    polyData->GetBounds(segmentBounds_Segment);
  }
  else if (displayNode->GetDisplayRepresentationName2D() == vtkSegmentationConverter::GetBinaryLabelmapRepresentationName() || //
           displayNode->GetDisplayRepresentationName2D() == vtkSegmentationConverter::GetFractionalLabelmapRepresentationName())
  {
    vtkOrientedImageData* imageData = vtkOrientedImageData::SafeDownCast(segment->GetRepresentation(displayNode->GetDisplayRepresentationName2D()));
    if (!imageData)
    {
      return false;
    }
    imageData->GetBounds(segmentBounds_Segment);
  }
  else
  {
    segment->GetBounds(segmentBounds_Segment);
  }

  vtkSmartPointer<vtkGeneralTransform> segmentationToSliceTransform = vtkSmartPointer<vtkGeneralTransform>::New();
  vtkNew<vtkMatrix4x4> rasToSliceXY;
  vtkMatrix4x4::Invert(this->SliceXYToRAS, rasToSliceXY.GetPointer());
  segmentationToSliceTransform->Concatenate(rasToSliceXY.GetPointer());
  segmentationToSliceTransform->Concatenate(pipeline->NodeToWorldTransform);

  double segmentBounds_Slice[6] = { 0 };
  vtkOrientedImageDataResample::TransformBounds(segmentBounds_Segment, segmentationToSliceTransform, segmentBounds_Slice);

  bool visibleInCurrentSlice = true;

  // if segment does not intersect the slice plane then hide actors
  const double slicePositionTolerance = 0.1;
  if ((segmentBounds_Slice[4] < -slicePositionTolerance && segmentBounds_Slice[5] < -slicePositionTolerance) //
      || (segmentBounds_Slice[4] > slicePositionTolerance && segmentBounds_Slice[5] > slicePositionTolerance))
  {
    visibleInCurrentSlice = false;
  }
  else
  {
    int outlineWidth = displayNode->GetSliceIntersectionThickness();
    for (int i = 0; i < 3; i++)
    {
      int startExtent = int(floor(segmentBounds_Slice[i * 2]) - outlineWidth);
      int endExtent = int(ceil(segmentBounds_Slice[i * 2 + 1]) + outlineWidth);
      if (segmentBounds_Slice[i * 2] < startExtent)
      {
        segmentBounds_Slice[i * 2] = startExtent;
      }
      if (segmentBounds_Slice[i * 2 + 1] > endExtent)
      {
        segmentBounds_Slice[i * 2 + 1] = endExtent;
      }
    }
    if (segmentBounds_Slice[0] > segmentBounds_Slice[1] //
        || segmentBounds_Slice[2] > segmentBounds_Slice[3])
    {
      visibleInCurrentSlice = false;
    }
  }

  return visibleInCurrentSlice;
}

//---------------------------------------------------------------------------
// vtkMRMLSegmentationDisplayPipeline2D methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D::vtkMRMLSegmentationDisplayPipeline2D()
{
  this->Internal = new vtkInternal(this);
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline2D::~vtkMRMLSegmentationDisplayPipeline2D()
{
  delete this->Internal;
  this->Internal = nullptr;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::UpdateSegmentPipelines()
{
  vtkMRMLSegmentationDisplayNode* displayNode = this->GetSegmentationDisplayNode();
  vtkMRMLSegmentationNode* segmentationNode = this->GetSegmentationNode();
  vtkSegmentation* segmentation = segmentationNode ? segmentationNode->GetSegmentation() : nullptr;
  if (!segmentation)
  {
    this->Internal->RemoveAllSegmentPipelines();
    return;
  }

  // Make sure the requested representation exists
  std::string shownRepresentationName = displayNode->GetDisplayRepresentationName2D();
  if (shownRepresentationName.empty())
  {
    // Hide segmentation if there is no 2D representation to show
    this->Internal->HideAllSegmentPipelines();
    return;
  }
  // If the representation is created now then the segmentation invokes events, which set the SegmentsModified
  // and GeometryModified flags (update requests are ignored while the pipeline is being updated).
  if (!segmentation->CreateRepresentation(shownRepresentationName))
  {
    this->Internal->HideAllSegmentPipelines();
    return;
  }

  this->Internal->UpdateSliceXYToRAS();

  bool segmentPipelineAdded = false;
  if (this->SegmentsModified)
  {
    segmentPipelineAdded = this->Internal->UpdateSegmentPipelines(displayNode, this->Internal->Pipelines);
  }
  if (this->GeometryModified || segmentPipelineAdded)
  {
    this->Internal->UpdateDisplayableTransforms(segmentationNode);
  }
  this->Internal->UpdateDisplayNodePipeline(displayNode, this->Internal->Pipelines);
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline2D::GetVisibleSegmentsForPosition(double ras[3], vtkStringArray* segmentIDs, vtkDoubleArray* segmentValues /*=nullptr*/)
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

  vtkMRMLSegmentationDisplayNode* displayNode = this->GetSegmentationDisplayNode();
  if (!displayNode || !this->GetViewNode())
  {
    return;
  }

  bool displayNodeVisible = this->Internal->IsVisible(displayNode);
  if (!displayNodeVisible)
  {
    return;
  }

  // Get segmentation
  vtkMRMLSegmentationNode* segmentationNode = this->GetSegmentationNode();
  if (!segmentationNode)
  {
    return;
  }
  vtkSegmentation* segmentation = segmentationNode->GetSegmentation();
  if (!segmentation)
  {
    return;
  }

  // Get name of displayed representation
  std::string shownRepresenatationName = displayNode->GetDisplayRepresentationName2D();

  // For all pipelines (pipeline per segment)
  std::set<std::string> segmentIDsAtPosition;
  std::map<std::string, double> valueForSegment;

  for (vtkInternal::PipelineMapType::iterator pipelineIt = this->Internal->Pipelines.begin(); pipelineIt != this->Internal->Pipelines.end(); ++pipelineIt)
  {
    vtkInternal::Pipeline* pipeline = pipelineIt->second;

    // Get displayed representation
    vtkPolyData* polyData = vtkPolyData::SafeDownCast(pipelineIt->first);
    vtkOrientedImageData* imageData = vtkOrientedImageData::SafeDownCast(pipelineIt->first);
    if (imageData)
    {
      int* imageExtent = imageData->GetExtent();
      if (imageExtent[0] > imageExtent[1] || imageExtent[2] > imageExtent[3] || imageExtent[4] > imageExtent[5])
      {
        continue;
      }

      // Decide if point is in segment (image data)
      vtkNew<vtkMatrix4x4> segmentationToOrientedImageIjkMatrix;
      imageData->GetWorldToImageMatrix(segmentationToOrientedImageIjkMatrix.GetPointer());
      vtkNew<vtkGeneralTransform> worldToOrientedImageIjkToTransform;
      worldToOrientedImageIjkToTransform->Concatenate(segmentationToOrientedImageIjkMatrix.GetPointer());
      worldToOrientedImageIjkToTransform->Concatenate(pipeline->WorldToNodeTransform);
      double* ijkDouble = worldToOrientedImageIjkToTransform->TransformPoint(ras);
      int ijk[3] = { (int)(ijkDouble[0] + 0.5), (int)(ijkDouble[1] + 0.5), (int)(ijkDouble[2] + 0.5) };
      if (ijk[0] < imageExtent[0] || ijk[0] > imageExtent[1] || //
          ijk[1] < imageExtent[2] || ijk[1] > imageExtent[3] || //
          ijk[2] < imageExtent[4] || ijk[2] > imageExtent[5])
      {
        continue;
      }
      double voxelValue = imageData->GetScalarComponentAsDouble(ijk[0], ijk[1], ijk[2], 0);

      vtkDoubleArray* scalarRange =
        vtkDoubleArray::SafeDownCast(imageData->GetFieldData()->GetAbstractArray(vtkSegmentationConverter::GetScalarRangeFieldName()));

      double minimumValue = 0.0;
      if (scalarRange && scalarRange->GetNumberOfValues() == 2)
      {
        minimumValue = scalarRange->GetValue(0);
      }

      if (voxelValue <= minimumValue)
      {
        continue;
      }

      for (int i = 0; i < segmentation->GetNumberOfSegments(); ++i)
      {
        vtkSegment* segment = segmentation->GetNthSegment(i);
        std::string segmentID = segmentation->GetSegmentIdBySegment(segment);

        // Skip if segment is not visible in the current slice
        if (!this->Internal->IsSegmentVisibleInCurrentSlice(displayNode, pipeline, segmentID))
        {
          continue;
        }

        // Get visibility
        vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
        displayNode->GetSegmentDisplayProperties(segmentID, properties);
        bool segmentVisible = displayNodeVisible && properties.Visible //
                              && (properties.Visible2DOutline || properties.Visible2DFill);
        if (!segmentVisible)
        {
          continue;
        }

        int labelmapValue = segment->GetLabelValue();
        if ((shownRepresenatationName == vtkSegmentationConverter::GetBinaryLabelmapRepresentationName() && voxelValue != labelmapValue) || //
            segment->GetRepresentation(shownRepresenatationName) != imageData)
        {
          continue;
        }
        segmentIDsAtPosition.insert(segmentID);

        if (shownRepresenatationName == vtkSegmentationConverter::GetFractionalLabelmapRepresentationName())
        {
          valueForSegment.insert(std::make_pair(segmentID, voxelValue));
        }
      }
    }
    else if (polyData)
    {
      if (polyData->GetNumberOfPoints() == 0)
      {
        continue;
      }

      // Use poly data that is displayed in the slice view
      vtkPolyData* sliceFillPolyData = pipeline->Triangulator->GetOutput();
      if (!sliceFillPolyData)
      {
        continue;
      }
      double tolerance = 0.0001;
      int subId = -1;
      double dist2 = 0.0;
      double pcoords[3] = { 0.0, 0.0, 0.0 };
      double* weights = new double[sliceFillPolyData->GetMaxCellSize()];
      for (int index = 0; index < sliceFillPolyData->GetNumberOfCells(); ++index)
      {
        vtkCell* cell = sliceFillPolyData->GetCell(index);
        // If out of bounds, then do not investigate this cell further
        double* bounds = cell->GetBounds();
        if (ras[0] < bounds[0] - tolerance || ras[0] > bounds[1] + tolerance || //
            ras[1] < bounds[2] - tolerance || ras[1] > bounds[3] + tolerance || //
            ras[2] < bounds[4] - tolerance || ras[2] > bounds[5] + tolerance)
        {
          continue;
        }
        // Inside bounds the position is evaluated in the cell
        if (cell->EvaluatePosition(ras, nullptr, subId, pcoords, dist2, weights) == 1)
        {
          std::string segmentID;
          for (int i = 0; i < segmentation->GetNumberOfSegments(); ++i)
          {
            vtkSegment* segment = segmentation->GetNthSegment(i);
            if (pipelineIt->first == segment->GetRepresentation(displayNode->GetDisplayRepresentationName2D()))
            {
              segmentID = segmentation->GetSegmentIdBySegment(segment);
              break;
            }
          }
          if (!segmentID.empty())
          {
            segmentIDsAtPosition.insert(segmentID);
          }
          break;
        }
      }
    }
  } // For each pipeline (=segment)

  for (std::set<std::string>::iterator segmentIt = segmentIDsAtPosition.begin(); segmentIt != segmentIDsAtPosition.end(); ++segmentIt)
  {
    segmentIDs->InsertNextValue(*segmentIt);
    if (segmentValues)
    {
      segmentValues->InsertNextValue(valueForSegment[*segmentIt]);
    }
  }
}
