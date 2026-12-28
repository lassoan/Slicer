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

#include "vtkMRMLSegmentationDisplayPipeline3D.h"

#include "vtkSegmentationLabelmapSurfaceMapper.h"

// Segmentations includes
#include "vtkMRMLSegmentationNode.h"
#include "vtkMRMLSegmentationDisplayNode.h"

// MRML includes
#include <vtkMRMLClipNode.h>
#include <vtkMRMLFolderDisplayNode.h>
#include <vtkMRMLScene.h>
#include <vtkMRMLTransformNode.h>
#include <vtkMRMLViewNode.h>

// vtkAddon includes
#include <vtkCapPolyData.h>

// SegmentationCore includes
#include <vtkBinaryLabelmapToClosedSurfaceConversionRule.h>
#include <vtkOrientedImageData.h>
#include <vtkOrientedImageDataResample.h>
#include <vtkSegmentationConverter.h>

// VTK includes
#include <vtkAddonMathUtilities.h>
#include <vtkClipPolyData.h>
#include <vtkDataSetAttributes.h>
#include <vtkDoubleArray.h>
#include <vtkExtractPolyDataGeometry.h>
#include <vtkGeneralTransform.h>
#include <vtkImplicitBoolean.h>
#include <vtkLookupTable.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPlane.h>
#include <vtkPlaneCollection.h>
#include <vtkPlanes.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>
#include <vtkTransform.h>
#include <vtkTransformPolyDataFilter.h>
#include <vtkVariant.h>

// STD includes
#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <set>

//---------------------------------------------------------------------------
vtkStandardNewMacro(vtkMRMLSegmentationDisplayPipeline3D);

//---------------------------------------------------------------------------
class vtkMRMLSegmentationDisplayPipeline3D::vtkInternal
{
public:
  vtkInternal(vtkMRMLSegmentationDisplayPipeline3D* external);
  ~vtkInternal();

  struct Pipeline
  {

    Pipeline()
    {
      this->Actor = vtkSmartPointer<vtkActor>::New();
      vtkNew<vtkPolyDataMapper> mapper;
      mapper->SetScalarVisibility(false); // ignore any scalars that an input mesh may contain
      this->Actor->SetMapper(mapper.GetPointer());
      this->Actor->SetVisibility(false);

      this->CapActor = vtkSmartPointer<vtkActor>::New();
      vtkNew<vtkPolyDataMapper> capMapper;
      capMapper->SetScalarVisibility(false); // ignore any scalars that an input mesh may contain
      this->CapActor->SetMapper(capMapper.GetPointer());
      this->CapActor->SetVisibility(false);

      this->NodeToWorldTransform = vtkSmartPointer<vtkGeneralTransform>::New();
      this->ModelWarper = vtkSmartPointer<vtkTransformPolyDataFilter>::New();
      this->ModelWarper->SetTransform(this->NodeToWorldTransform);

      this->Clipper = vtkSmartPointer<vtkClipPolyData>::New();
      this->Clipper->SetInputConnection(this->ModelWarper->GetOutputPort());

      this->ExtractPolyData = vtkSmartPointer<vtkExtractPolyDataGeometry>::New();
      this->ExtractPolyData->SetInputConnection(this->ModelWarper->GetOutputPort());
      this->ExtractPolyData->ExtractInsideOff();

      this->Capper = vtkSmartPointer<vtkCapPolyData>::New();
      this->Capper->SetInputConnection(this->ModelWarper->GetOutputPort());

      mapper->SetInputConnection(this->ModelWarper->GetOutputPort());

      this->FastTransformationNodeToWorldMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
      this->UsingFastTransformation = false;
    }

    vtkSmartPointer<vtkActor> Actor;
    vtkSmartPointer<vtkActor> CapActor;
    vtkSmartPointer<vtkGeneralTransform> NodeToWorldTransform;
    vtkSmartPointer<vtkTransformPolyDataFilter> ModelWarper;
    vtkSmartPointer<vtkClipPolyData> Clipper;
    vtkSmartPointer<vtkExtractPolyDataGeometry> ExtractPolyData;
    vtkSmartPointer<vtkCapPolyData> Capper;

    // Cached matrix for linear transforms (used with SetUserMatrix for performance)
    // Mutable because these are cache/state tracking members
    mutable vtkSmartPointer<vtkMatrix4x4> FastTransformationNodeToWorldMatrix;
    mutable bool UsingFastTransformation;
  };

  typedef std::map<std::string, const Pipeline*> PipelineMapType; // first: segment ID; second: display pipeline
  PipelineMapType Pipelines;

  /// Display pipeline of the segments of a binary labelmap layer, used when the 3D representation is binary labelmap.
  /// The labelmap is rendered as smooth surfaces, computed on the GPU. All shown segments of a layer are shown by one
  /// pipeline, each with its own color and opacity (the mapper composites translucent segments front to back,
  /// with the surfaces where segments touch each other).
  struct LabelmapPipeline
  {
    LabelmapPipeline()
    {
      this->Mapper = vtkSmartPointer<vtkSegmentationLabelmapSurfaceMapper>::New();
      this->Actor = vtkSmartPointer<vtkActor>::New();
      this->Actor->SetMapper(this->Mapper);
      this->ImageToWorldMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
      this->Actor->SetUserMatrix(this->ImageToWorldMatrix);
    }
    vtkSmartPointer<vtkActor> Actor;
    vtkSmartPointer<vtkSegmentationLabelmapSurfaceMapper> Mapper;
    vtkSmartPointer<vtkMatrix4x4> ImageToWorldMatrix;
    /// Pickable segments shown by the pipeline
    std::map<int, std::string> PickableSegmentIDsByLabel;
  };
  /// first: shared labelmap of the layer
  typedef std::map<vtkOrientedImageData*, LabelmapPipeline> LabelmapPipelineMapType;
  LabelmapPipelineMapType LabelmapPipelines;

  /// Labelmap resampled into world coordinates, for segmentations under non-linear transforms
  struct TransformedLabelmap
  {
    vtkSmartPointer<vtkOrientedImageData> Labelmap;
    vtkMTimeType SourceLabelmapTime{ 0 };
    vtkSmartPointer<vtkGeneralTransform> NodeToWorldTransform;
  };
  std::map<vtkOrientedImageData*, TransformedLabelmap> TransformedLabelmaps;
  vtkOrientedImageData* GetTransformedLabelmap(vtkOrientedImageData* labelmap, vtkGeneralTransform* nodeToWorld);

  // Transforms
  void GetNodeTransformToWorld(vtkMRMLTransformableNode* node, vtkGeneralTransform* transformToWorld);

  // Segment pipelines
  Pipeline* CreateSegmentPipeline(std::string segmentID);
  void DeleteSegmentPipeline(const Pipeline* pipeline);
  void RemoveAllSegmentPipelines();
  void UpdateSegmentPipelines(vtkMRMLSegmentationDisplayNode* displayNode, PipelineMapType& segmentPipelines);
  void UpdateDisplayNodePipeline(vtkMRMLSegmentationDisplayNode* displayNode, PipelineMapType& segmentPipelines);
  void UpdateLabelmapPipelines(vtkMRMLSegmentationDisplayNode* displayNode,
                               bool visible,
                               double hierarchyOpacity,
                               vtkMRMLDisplayNode* genericDisplayNode,
                               vtkMRMLDisplayNode* overrideHierarchyDisplayNode);
  void RemoveLabelmapPipelines();

  // Helper functions
  bool IsVisible(vtkMRMLSegmentationDisplayNode* displayNode);

private:
  vtkMRMLSegmentationDisplayPipeline3D* External;
};

//---------------------------------------------------------------------------
// vtkInternal methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::vtkInternal(vtkMRMLSegmentationDisplayPipeline3D* external)
  : External(external)
{
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::~vtkInternal()
{
  this->RemoveLabelmapPipelines();
  this->RemoveAllSegmentPipelines();
}

//---------------------------------------------------------------------------
bool vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::IsVisible(vtkMRMLSegmentationDisplayNode* displayNode)
{
  return displayNode                                                               //
         && displayNode->GetVisibility(this->External->GetViewNode()->GetID()) //
         && displayNode->GetOpacity3D() > 0;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::GetNodeTransformToWorld(vtkMRMLTransformableNode* node, vtkGeneralTransform* transformToWorld)
{
  if (!node || !transformToWorld)
  {
    return;
  }

  vtkMRMLTransformNode* tnode = node->GetParentTransformNode();

  transformToWorld->Identity();
  if (tnode)
  {
    tnode->GetTransformToWorld(transformToWorld);
  }
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::Pipeline* vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::CreateSegmentPipeline(
  std::string vtkNotUsed(segmentID))
{
  Pipeline* pipeline = new Pipeline();
  this->External->AddProp(pipeline->Actor);
  this->External->AddProp(pipeline->CapActor);
  return pipeline;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::DeleteSegmentPipeline(const Pipeline* pipeline)
{
  this->External->RemoveProp(pipeline->Actor);
  this->External->RemoveProp(pipeline->CapActor);
  delete pipeline;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::RemoveAllSegmentPipelines()
{
  for (PipelineMapType::iterator pipelineIt = this->Pipelines.begin(); pipelineIt != this->Pipelines.end(); ++pipelineIt)
  {
    this->DeleteSegmentPipeline(pipelineIt->second);
  }
  this->Pipelines.clear();
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::UpdateSegmentPipelines(vtkMRMLSegmentationDisplayNode* displayNode, PipelineMapType& segmentPipelines)
{
  // Get segmentation
  vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode());
  if (!segmentationNode)
  {
    return;
  }
  vtkSegmentation* segmentation = segmentationNode->GetSegmentation();
  if (!segmentation)
  {
    return;
  }

  // Make sure each segment has a pipeline
  std::vector<std::string> segmentIDs;
  segmentation->GetSegmentIDs(segmentIDs);
  for (std::vector<std::string>::const_iterator segmentIdIt = segmentIDs.begin(); segmentIdIt != segmentIDs.end(); ++segmentIdIt)
  {
    // If segment does not have a pipeline, create one
    PipelineMapType::iterator pipelineIt = segmentPipelines.find(*segmentIdIt);
    if (pipelineIt == segmentPipelines.end())
    {
      segmentPipelines[*segmentIdIt] = this->CreateSegmentPipeline(*segmentIdIt);
      vtkNew<vtkGeneralTransform> nodeToWorld;
      this->GetNodeTransformToWorld(segmentationNode, nodeToWorld.GetPointer());
      // It is important to only update the transform if the transform chain is actually changed,
      // because recomputing a non-linear transformation on a complex model may be very time-consuming.
      if (!vtkMRMLTransformNode::AreTransformsEqual(nodeToWorld.GetPointer(), segmentPipelines[*segmentIdIt]->NodeToWorldTransform))
      {
        segmentPipelines[*segmentIdIt]->NodeToWorldTransform->DeepCopy(nodeToWorld);
      }
    }
  }

  // Make sure each pipeline belongs to an existing segment
  PipelineMapType::iterator pipelineIt = segmentPipelines.begin();
  while (pipelineIt != segmentPipelines.end())
  {
    const Pipeline* pipeline = pipelineIt->second;
    vtkSegment* segment = segmentation->GetSegment(pipelineIt->first);
    if (segment == nullptr)
    {
      PipelineMapType::iterator erasedIt = pipelineIt;
      ++pipelineIt;
      segmentPipelines.erase(erasedIt);
      this->DeleteSegmentPipeline(pipeline);
    }
    else
    {
      ++pipelineIt;
    }
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::UpdateDisplayNodePipeline(vtkMRMLSegmentationDisplayNode* displayNode,
                                                                                  PipelineMapType& segmentPipelines)
{
  // Sets visibility, set pipeline polydata input, update color
  if (!displayNode)
  {
    return;
  }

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

  bool displayNodeVisible = this->IsVisible(displayNode);

  // Determine which representation to show
  std::string shownRepresentationName = displayNode->GetDisplayRepresentationName3D();
  bool showLabelmap = (shownRepresentationName == vtkSegmentationConverter::GetSegmentationBinaryLabelmapRepresentationName());
  if (shownRepresentationName.empty() || showLabelmap)
  {
    // Hide poly data if there is no poly data representation to show
    for (PipelineMapType::iterator pipelineIt = segmentPipelines.begin(); pipelineIt != segmentPipelines.end(); ++pipelineIt)
    {
      pipelineIt->second->Actor->SetVisibility(false);
      pipelineIt->second->CapActor->SetVisibility(false);
    }
  }
  if (showLabelmap)
  {
    this->UpdateLabelmapPipelines(displayNode, hierarchyVisibility && displayNodeVisible, hierarchyOpacity, genericDisplayNode, overrideHierarchyDisplayNode);
    return;
  }
  this->RemoveLabelmapPipelines();
  if (shownRepresentationName.empty())
  {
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
  if (!segmentation->CreateRepresentation(shownRepresentationName))
  {
    return;
  }

  // For all pipelines (pipeline per segment)
  for (PipelineMapType::iterator pipelineIt = segmentPipelines.begin(); pipelineIt != segmentPipelines.end(); ++pipelineIt)
  {
    const Pipeline* pipeline = pipelineIt->second;

    // Update visibility
    vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
    displayNode->GetSegmentDisplayProperties(pipelineIt->first, properties);
    bool segmentVisible = hierarchyVisibility && displayNodeVisible && properties.Visible && properties.Visible3D;
    bool clipping = displayNode->GetClipping();
    vtkMRMLClipNode* clipNode = displayNode->GetClipNode();
    int numberOfClipNodes = clipNode ? clipNode->GetNumberOfClippingNodes() : 0;
    if (clipping && clipNode)
    {
      bool allClippingOff = true;
      for (int i = 0; i < numberOfClipNodes; ++i)
      {
        if (clipNode->GetNthClippingNodeState(i) != vtkMRMLClipNode::ClipOff)
        {
          allClippingOff = false;
          break;
        }
      }
      if (allClippingOff)
      {
        clipping = false;
      }
    }
    bool capSurface = clipping && displayNode->GetClippingCapSurface();
    bool clipOutline = clipping && displayNode->GetClippingOutline();
    pipeline->Actor->SetVisibility(segmentVisible);
    pipeline->CapActor->SetVisibility(segmentVisible && (capSurface || clipOutline));
    if (!segmentVisible)
    {
      continue;
    }

    // Get poly data to display
    vtkPolyData* polyData = vtkPolyData::SafeDownCast(segmentation->GetSegmentRepresentation(pipelineIt->first, shownRepresentationName));
    if (!polyData || polyData->GetNumberOfPoints() == 0)
    {
      pipeline->Actor->SetVisibility(false);
      pipeline->CapActor->SetVisibility(false);
      continue;
    }

    // We use a fast rendering path (positioning the actor in the renderer instead of transforming
    // each polydata point using the CPU-based warping filter) if the segmentation is only under
    // a linear transform.
    vtkMRMLTransformNode* transformNode = segmentationNode->GetParentTransformNode();
    bool fastTransformation = (transformNode == nullptr) || transformNode->IsTransformToWorldLinear();

    if (fastTransformation)
    {
      // Fast clip path: mesh stays in node coordinate system. SetUserMatrix handles the transform to world.

      vtkNew<vtkMatrix4x4> nodeToWorldMatrix;
      if (transformNode)
      {
        transformNode->GetMatrixTransformToWorld(nodeToWorldMatrix);
      }

      bool needsUpdate =
        !pipeline->UsingFastTransformation || !vtkAddonMathUtilities::MatrixAreEqual(pipeline->FastTransformationNodeToWorldMatrix, nodeToWorldMatrix);
      if (needsUpdate)
      {
        pipeline->UsingFastTransformation = true;
        // Save state for fast path
        pipeline->FastTransformationNodeToWorldMatrix->DeepCopy(nodeToWorldMatrix);
        // Fast path: apply linear transform via SetUserMatrix (GPU-side, zero CPU cost)
        pipeline->Actor->SetUserMatrix(nodeToWorldMatrix);
        pipeline->CapActor->SetUserMatrix(nodeToWorldMatrix);
      }

      if (clipping && clipNode)
      {
        // Linear transform with clipping
        // Connect clipper/extractor/capper to polyData (bypass ModelWarper)

        vtkImplicitFunction* clipFunction = clipNode->GetImplicitFunctionWorld();
        vtkNew<vtkImplicitBoolean> implicitBoolean;
        implicitBoolean->AddFunction(clipFunction);

        // Transform the clipping function from world coordinate system to the node coordinate system.
        vtkNew<vtkTransform> nodeToWorldLinear;
        nodeToWorldLinear->SetMatrix(nodeToWorldMatrix);
        implicitBoolean->SetTransform(nodeToWorldLinear);

        pipeline->Clipper->SetClipFunction(implicitBoolean);
        pipeline->ExtractPolyData->SetImplicitFunction(implicitBoolean);
        pipeline->Capper->SetClipFunction(implicitBoolean);

        if (pipeline->Clipper->GetInputDataObject(0, 0) != polyData)
        {
          pipeline->Clipper->SetInputData(polyData);
        }
        if (pipeline->ExtractPolyData->GetInputDataObject(0, 0) != polyData)
        {
          pipeline->ExtractPolyData->SetInputData(polyData);
        }
        if (pipeline->Capper->GetInputDataObject(0, 0) != polyData)
        {
          pipeline->Capper->SetInputData(polyData);
        }

        if (clipNode->GetClippingMethod() == vtkMRMLClipNode::Straight)
        {
          pipeline->Actor->GetMapper()->SetInputConnection(pipeline->Clipper->GetOutputPort());
        }
        else
        {
          pipeline->Actor->GetMapper()->SetInputConnection(pipeline->ExtractPolyData->GetOutputPort());
        }
        pipeline->CapActor->GetMapper()->SetInputConnection(pipeline->Capper->GetOutputPort());
      }
      else
      {
        // Linear transform without clipping: connect polyData directly to the mapper (bypass ModelWarper and clipper/extractor/capper)
        vtkPolyDataMapper* mapper = vtkPolyDataMapper::SafeDownCast(pipeline->Actor->GetMapper());
        if (mapper->GetInputDataObject(0, 0) != polyData)
        {
          mapper->SetInputData(polyData);
        }
      }
    }
    else
    {
      // General (slow) path: update NodeToWorldTransform and feed ModelWarper.
      // Works for non-linear transforms, with or without clipping.

      pipeline->UsingFastTransformation = false;
      vtkNew<vtkGeneralTransform> nodeToWorld;
      this->GetNodeTransformToWorld(segmentationNode, nodeToWorld.GetPointer());
      if (!vtkMRMLTransformNode::AreTransformsEqual(nodeToWorld.GetPointer(), pipeline->NodeToWorldTransform))
      {
        pipeline->NodeToWorldTransform->DeepCopy(nodeToWorld);
      }

      if (pipeline->ModelWarper->GetInputDataObject(0, 0) != polyData)
      {
        pipeline->ModelWarper->SetInputData(polyData);
      }

      if (clipNode && clipping)
      {
        // Non-linear transform with clipping

        pipeline->Clipper->SetInputConnection(pipeline->ModelWarper->GetOutputPort());
        pipeline->ExtractPolyData->SetInputConnection(pipeline->ModelWarper->GetOutputPort());
        pipeline->Capper->SetInputConnection(pipeline->ModelWarper->GetOutputPort());

        vtkImplicitFunction* clipFunction = clipNode->GetImplicitFunctionWorld();
        pipeline->Clipper->SetClipFunction(clipFunction);
        pipeline->ExtractPolyData->SetImplicitFunction(clipFunction);
        pipeline->Capper->SetClipFunction(clipFunction);

        if (clipNode->GetClippingMethod() == vtkMRMLClipNode::Straight)
        {
          pipeline->Actor->GetMapper()->SetInputConnection(pipeline->Clipper->GetOutputPort());
        }
        else
        {
          pipeline->Actor->GetMapper()->SetInputConnection(pipeline->ExtractPolyData->GetOutputPort());
        }
        pipeline->CapActor->GetMapper()->SetInputConnection(pipeline->Capper->GetOutputPort());
      }
      else
      {
        // Non-linear transform, no clipping
        pipeline->Actor->GetMapper()->SetInputConnection(pipeline->ModelWarper->GetOutputPort());
      }

      // Model is already in the world coordinate system
      pipeline->Actor->SetUserMatrix(nullptr);
      pipeline->CapActor->SetUserMatrix(nullptr);
    }

    // Get displayed color (if no override is defined then use the color from the segment)
    double color[3] = { vtkSegment::SEGMENT_COLOR_INVALID[0], vtkSegment::SEGMENT_COLOR_INVALID[1], vtkSegment::SEGMENT_COLOR_INVALID[2] };
    if (overrideHierarchyDisplayNode)
    {
      overrideHierarchyDisplayNode->GetColor(color);
    }
    else
    {
      displayNode->GetSegmentColor(pipelineIt->first, color);
    }

    pipeline->Actor->SetPickable(segmentationNode->GetSelectable() && properties.Pickable);
    pipeline->Actor->SetTexture(nullptr);
    pipeline->CapActor->SetPickable(segmentationNode->GetSelectable() && properties.Pickable);
    pipeline->CapActor->SetTexture(nullptr);

    // Update pipeline actor
    vtkProperty* actorProperty = pipeline->Actor->GetProperty();
    actorProperty->SetRepresentation(genericDisplayNode->GetRepresentation());
    actorProperty->SetPointSize(genericDisplayNode->GetPointSize());
    actorProperty->SetLineWidth(genericDisplayNode->GetLineWidth());
    actorProperty->SetLighting(genericDisplayNode->GetLighting());
    actorProperty->SetInterpolation(genericDisplayNode->GetInterpolation());
    actorProperty->SetShading(genericDisplayNode->GetShading());
    actorProperty->SetFrontfaceCulling(genericDisplayNode->GetFrontfaceCulling());
    actorProperty->SetBackfaceCulling(genericDisplayNode->GetBackfaceCulling());

    actorProperty->SetColor(color[0], color[1], color[2]);

    double opacity = hierarchyOpacity * properties.Opacity3D * displayNode->GetOpacity3D() * genericDisplayNode->GetOpacity();
    actorProperty->SetOpacity(opacity);

    if (genericDisplayNode->GetSelected())
    {
      actorProperty->SetAmbient(genericDisplayNode->GetSelectedAmbient());
      actorProperty->SetSpecular(genericDisplayNode->GetSelectedSpecular());
    }
    else
    {
      actorProperty->SetAmbient(genericDisplayNode->GetAmbient());
      actorProperty->SetSpecular(genericDisplayNode->GetSpecular());
    }
    actorProperty->SetDiffuse(genericDisplayNode->GetDiffuse());
    actorProperty->SetSpecularPower(genericDisplayNode->GetPower());
    actorProperty->SetMetallic(genericDisplayNode->GetMetallic());
    actorProperty->SetRoughness(genericDisplayNode->GetRoughness());
    actorProperty->SetEdgeVisibility(genericDisplayNode->GetEdgeVisibility());
    actorProperty->SetEdgeColor(genericDisplayNode->GetEdgeColor());

    // Update cap actor display properties
    pipeline->CapActor->GetProperty()->DeepCopy(actorProperty);

    // Create a lookup table to map cell data to colors.
    vtkNew<vtkLookupTable> lut;
    lut->SetTableRange(VTK_LINE, VTK_POLY_LINE);
    lut->SetNumberOfColors(1);
    lut->Build();
    lut->UseBelowRangeColorOn();
    lut->UseAboveRangeColorOn();
    lut->SetBelowRangeColor(color[0], color[1], color[2], capSurface ? opacity * displayNode->GetClippingCapOpacity() : 0.0);
    lut->SetAboveRangeColor(color[0], color[1], color[2], capSurface ? opacity * displayNode->GetClippingCapOpacity() : 0.0);
    lut->SetTableValue(0, 0.0, 0.0, 0.0, clipOutline ? opacity : 0.0);

    vtkMapper* capMapper = pipeline->CapActor->GetMapper();
    capMapper->SetScalarModeToUseCellData();
    capMapper->UseLookupTableScalarRangeOn();
    capMapper->SetColorModeToMapScalars();
    capMapper->SetLookupTable(lut);
    capMapper->SetScalarVisibility(true);
  }
}

//---------------------------------------------------------------------------
vtkOrientedImageData* vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::GetTransformedLabelmap(vtkOrientedImageData* labelmap,
                                                                                                vtkGeneralTransform* nodeToWorld)
{
  TransformedLabelmap& transformed = this->TransformedLabelmaps[labelmap];
  bool labelmapCurrent = transformed.Labelmap && transformed.SourceLabelmapTime == labelmap->GetMTime();
  if (labelmapCurrent && vtkMRMLTransformNode::AreTransformsEqual(nodeToWorld, transformed.NodeToWorldTransform))
  {
    return transformed.Labelmap;
  }
  // Resample the labelmap (on the CPU) into world coordinates
  transformed.Labelmap = vtkSmartPointer<vtkOrientedImageData>::New();
  transformed.Labelmap->DeepCopy(labelmap);
  vtkOrientedImageDataResample::TransformOrientedImage(transformed.Labelmap, nodeToWorld, false, true);
  transformed.SourceLabelmapTime = labelmap->GetMTime();
  transformed.NodeToWorldTransform = vtkSmartPointer<vtkGeneralTransform>::New();
  transformed.NodeToWorldTransform->DeepCopy(nodeToWorld);
  return transformed.Labelmap;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::UpdateLabelmapPipelines(vtkMRMLSegmentationDisplayNode* displayNode,
                                                                                bool visible,
                                                                                double hierarchyOpacity,
                                                                                vtkMRMLDisplayNode* genericDisplayNode,
                                                                                vtkMRMLDisplayNode* overrideHierarchyDisplayNode)
{
  vtkMRMLSegmentationNode* segmentationNode = vtkMRMLSegmentationNode::SafeDownCast(displayNode->GetDisplayableNode());
  vtkSegmentation* segmentation = segmentationNode ? segmentationNode->GetSegmentation() : nullptr;
  if (!segmentation)
  {
    this->RemoveLabelmapPipelines();
    return;
  }

  // Transform from the segmentation node to world. Labelmaps under non-linear transforms are resampled into world coordinates.
  vtkNew<vtkMatrix4x4> nodeToWorldMatrix;
  vtkMRMLTransformNode* transformNode = segmentationNode->GetParentTransformNode();
  vtkSmartPointer<vtkGeneralTransform> nonLinearNodeToWorld;
  if (transformNode)
  {
    if (transformNode->IsTransformToWorldLinear())
    {
      transformNode->GetMatrixTransformToWorld(nodeToWorldMatrix);
    }
    else
    {
      nonLinearNodeToWorld = vtkSmartPointer<vtkGeneralTransform>::New();
      this->GetNodeTransformToWorld(segmentationNode, nonLinearNodeToWorld);
    }
  }

  // Shown segments of each labelmap layer, with their opacities
  const char* binaryLabelmapName = vtkSegmentationConverter::GetSegmentationBinaryLabelmapRepresentationName();
  std::map<vtkOrientedImageData*, std::vector<std::pair<std::string, double>>> shownSegmentIDsInPipelines;
  double displayOpacity = hierarchyOpacity * displayNode->GetOpacity3D() * genericDisplayNode->GetOpacity();
  if (visible && displayOpacity > 0.0)
  {
    std::vector<std::string> segmentIDs;
    segmentation->GetSegmentIDs(segmentIDs);
    for (const std::string& segmentID : segmentIDs)
    {
      vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
      displayNode->GetSegmentDisplayProperties(segmentID, properties);
      double opacity = displayOpacity * properties.Opacity3D;
      if (!properties.Visible || !properties.Visible3D || opacity <= 0.0)
      {
        continue;
      }
      vtkOrientedImageData* labelmap = vtkOrientedImageData::SafeDownCast(segmentation->GetSegmentRepresentation(segmentID, binaryLabelmapName));
      if (!labelmap)
      {
        continue;
      }
      shownSegmentIDsInPipelines[labelmap].push_back(std::make_pair(segmentID, std::min(opacity, 1.0)));
    }
  }

  LabelmapPipelineMapType& pipelines = this->LabelmapPipelines;

  // Remove pipelines that have no shown segments
  for (LabelmapPipelineMapType::iterator pipelineIt = pipelines.begin(); pipelineIt != pipelines.end();)
  {
    if (shownSegmentIDsInPipelines.find(pipelineIt->first) == shownSegmentIDsInPipelines.end())
    {
      this->External->RemoveProp(pipelineIt->second.Actor);
      pipelineIt = pipelines.erase(pipelineIt);
    }
    else
    {
      ++pipelineIt;
    }
  }

  // Resampled labelmaps that are not used anymore
  std::map<vtkOrientedImageData*, TransformedLabelmap>& transformedLabelmaps = this->TransformedLabelmaps;
  for (auto transformedIt = transformedLabelmaps.begin(); transformedIt != transformedLabelmaps.end();)
  {
    bool used = false;
    for (const auto& shownSegmentIDsInPipeline : shownSegmentIDsInPipelines)
    {
      used |= (nonLinearNodeToWorld && shownSegmentIDsInPipeline.first == transformedIt->first);
    }
    transformedIt = used ? std::next(transformedIt) : transformedLabelmaps.erase(transformedIt);
  }

  // Same smoothing as closed surface representation (negative value means smoothing is disabled)
  std::string smoothingFactorString = segmentation->GetConversionParameter(vtkBinaryLabelmapToClosedSurfaceConversionRule::GetSmoothingFactorParameterName());
  double smoothingFactor = smoothingFactorString.empty() ? 0.5 : std::clamp(vtkVariant(smoothingFactorString).ToDouble(), 0.0, 1.0);

  // Clipping
  vtkSmartPointer<vtkPlaneCollection> clippingPlanes;
  vtkMRMLClipNode* clipNode = displayNode->GetClipNode();
  if (displayNode->GetClipping() && clipNode)
  {
    clippingPlanes = vtkSmartPointer<vtkPlaneCollection>::New();
    clipNode->GetClippingPlanes(clippingPlanes);
    if (clippingPlanes->GetNumberOfItems() == 0)
    {
      clippingPlanes = nullptr;
    }
  }

  for (const auto& shownSegmentIDsInPipeline : shownSegmentIDsInPipelines)
  {
    vtkOrientedImageData* labelmap = shownSegmentIDsInPipeline.first;
    LabelmapPipelineMapType::iterator pipelineIt = pipelines.find(labelmap);
    if (pipelineIt == pipelines.end())
    {
      pipelineIt = pipelines.insert(std::make_pair(labelmap, LabelmapPipeline())).first;
      this->External->AddProp(pipelineIt->second.Actor);
    }
    LabelmapPipeline& pipeline = pipelineIt->second;
    if (nonLinearNodeToWorld)
    {
      labelmap = this->GetTransformedLabelmap(labelmap, nonLinearNodeToWorld);
    }
    pipeline.Mapper->SetLabelmap(labelmap);
    pipeline.Mapper->RemoveAllLabelColors();
    pipeline.PickableSegmentIDsByLabel.clear();
    for (const std::pair<std::string, double>& segmentIDAndOpacity : shownSegmentIDsInPipeline.second)
    {
      const std::string& segmentID = segmentIDAndOpacity.first;
      double color[3] = { vtkSegment::SEGMENT_COLOR_INVALID[0], vtkSegment::SEGMENT_COLOR_INVALID[1], vtkSegment::SEGMENT_COLOR_INVALID[2] };
      if (overrideHierarchyDisplayNode)
      {
        overrideHierarchyDisplayNode->GetColor(color);
      }
      else
      {
        displayNode->GetSegmentColor(segmentID, color);
      }
      int labelValue = segmentation->GetSegment(segmentID)->GetLabelValue();
      pipeline.Mapper->SetLabelColor(labelValue, color[0], color[1], color[2], segmentIDAndOpacity.second);
      vtkMRMLSegmentationDisplayNode::SegmentDisplayProperties properties;
      displayNode->GetSegmentDisplayProperties(segmentID, properties);
      if (segmentationNode->GetSelectable() && properties.Pickable)
      {
        pipeline.PickableSegmentIDsByLabel[labelValue] = segmentID;
      }
    }

    // Model coordinates of the mapper are IJK coordinates of the labelmap
    vtkNew<vtkMatrix4x4> imageToNodeMatrix;
    labelmap->GetImageToWorldMatrix(imageToNodeMatrix);
    vtkNew<vtkMatrix4x4> imageToWorldMatrix;
    vtkMatrix4x4::Multiply4x4(nodeToWorldMatrix, imageToNodeMatrix, imageToWorldMatrix);
    if (!vtkAddonMathUtilities::MatrixAreEqual(imageToWorldMatrix, pipeline.ImageToWorldMatrix))
    {
      pipeline.ImageToWorldMatrix->DeepCopy(imageToWorldMatrix);
    }

    pipeline.Mapper->SetSmoothingFactor(smoothingFactor);
    pipeline.Mapper->SetClippingPlanes(clippingPlanes);
    // ClipUnion clips away the union of the clipped spaces (keeps where all planes keep), ClipIntersection only their
    // intersection (keeps where any plane keeps), as for models
    pipeline.Mapper->SetKeepWhereAnyClippingPlaneKeeps(clipNode && clipNode->GetClipType() == vtkMRMLClipNode::ClipIntersection);
    pipeline.Mapper->SetCapClippedSurface(displayNode->GetClippingCapSurface());
    pipeline.Mapper->SetCapOpacity(displayNode->GetClippingCapOpacity());
    // Clipping outline as models show it: in the edge color of the display node
    pipeline.Mapper->SetClippingOutline(displayNode->GetClippingOutline());
    pipeline.Mapper->SetOutlineColor(displayNode->GetEdgeColor());
    pipeline.Mapper->SetOutlineWidth(std::max(1.0, static_cast<double>(displayNode->GetLineWidth())));

    vtkProperty* actorProperty = pipeline.Actor->GetProperty();
    // Opacities are those of the segments (set in the mapper)
    actorProperty->SetOpacity(1.0);
    actorProperty->SetAmbient(genericDisplayNode->GetSelected() ? genericDisplayNode->GetSelectedAmbient() : genericDisplayNode->GetAmbient());
    actorProperty->SetSpecular(genericDisplayNode->GetSelected() ? genericDisplayNode->GetSelectedSpecular() : genericDisplayNode->GetSpecular());
    actorProperty->SetDiffuse(genericDisplayNode->GetDiffuse());
    actorProperty->SetSpecularPower(genericDisplayNode->GetPower());
    pipeline.Actor->SetVisibility(true);
    // The mapper intersects pick rays with the labelmap (it is a vtkMRMLRayCastMapper, see vtkMRMLAccuratePicker),
    // the segment at the picked position is found by FindPickedDisplayNodeFromLabelmaps
    pipeline.Actor->SetPickable(!pipeline.PickableSegmentIDsByLabel.empty());
  }
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::vtkInternal::RemoveLabelmapPipelines()
{
  this->TransformedLabelmaps.clear();
  for (auto& pipeline : this->LabelmapPipelines)
  {
    this->External->RemoveProp(pipeline.second.Actor);
  }
  this->LabelmapPipelines.clear();
}

//---------------------------------------------------------------------------
// vtkMRMLSegmentationDisplayPipeline3D methods

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline3D::vtkMRMLSegmentationDisplayPipeline3D()
{
  this->Internal = new vtkInternal(this);
}

//---------------------------------------------------------------------------
vtkMRMLSegmentationDisplayPipeline3D::~vtkMRMLSegmentationDisplayPipeline3D()
{
  delete this->Internal;
  this->Internal = nullptr;
}

//---------------------------------------------------------------------------
void vtkMRMLSegmentationDisplayPipeline3D::UpdateSegmentPipelines()
{
  vtkMRMLSegmentationDisplayNode* displayNode = this->GetSegmentationDisplayNode();
  vtkMRMLSegmentationNode* segmentationNode = this->GetSegmentationNode();
  if (!segmentationNode || !segmentationNode->GetSegmentation())
  {
    this->Internal->RemoveLabelmapPipelines();
    this->Internal->RemoveAllSegmentPipelines();
    return;
  }
  this->Internal->UpdateSegmentPipelines(displayNode, this->Internal->Pipelines);
  this->Internal->UpdateDisplayNodePipeline(displayNode, this->Internal->Pipelines);
}

//---------------------------------------------------------------------------
std::string vtkMRMLSegmentationDisplayPipeline3D::GetSegmentIDForProp(vtkProp* prop)
{
  if (!prop)
  {
    return "";
  }
  for (const auto& segmentIDAndPipeline : this->Internal->Pipelines)
  {
    if (segmentIDAndPipeline.second->Actor.GetPointer() == prop)
    {
      return segmentIDAndPipeline.first;
    }
  }
  return "";
}

//---------------------------------------------------------------------------
std::string vtkMRMLSegmentationDisplayPipeline3D::GetLabelmapSegmentIDAtPosition(const double ras[3])
{
  for (auto& keyPipeline : this->Internal->LabelmapPipelines)
  {
    vtkInternal::LabelmapPipeline& pipeline = keyPipeline.second;
    if (!pipeline.Actor->GetVisibility() || pipeline.PickableSegmentIDsByLabel.empty())
    {
      continue;
    }
    vtkNew<vtkMatrix4x4> worldToImage;
    vtkMatrix4x4::Invert(pipeline.ImageToWorldMatrix, worldToImage);
    double rasPoint[4] = { ras[0], ras[1], ras[2], 1.0 };
    double ijk[4] = { 0.0, 0.0, 0.0, 1.0 };
    worldToImage->MultiplyPoint(rasPoint, ijk);
    int label = pipeline.Mapper->GetShownLabelAtPosition(ijk);
    auto segmentIt = pipeline.PickableSegmentIDsByLabel.find(label);
    if (segmentIt != pipeline.PickableSegmentIDsByLabel.end())
    {
      return segmentIt->second;
    }
  }
  return "";
}
