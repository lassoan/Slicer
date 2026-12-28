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

#ifndef __vtkMRMLSegmentationDisplayPipeline_h
#define __vtkMRMLSegmentationDisplayPipeline_h

#include "vtkSlicerSegmentationsModuleMRMLDisplayableManagerExport.h"

// LayerDM includes
#include "vtkMRMLLayerDMPipeline.h"

// VTK includes
#include <vtkSmartPointer.h>
#include <vtkWeakPointer.h>

// STD includes
#include <vector>

class vtkMRMLSegmentationDisplayNode;
class vtkMRMLSegmentationNode;
class vtkProp;

/// \brief Common base class of pipelines that display a segmentation in a view.
///
/// One pipeline is created for each segmentation display node in each view by the layer displayable manager.
/// The pipeline is updated when the display node, the view node, or the displayed segmentation is modified.
/// Subclasses create actors for the segments and update them from the display node.
class VTK_SLICER_SEGMENTATIONS_MODULE_MRMLDISPLAYABLEMANAGER_EXPORT vtkMRMLSegmentationDisplayPipeline : public vtkMRMLLayerDMPipeline
{
public:
  vtkAbstractTypeMacro(vtkMRMLSegmentationDisplayPipeline, vtkMRMLLayerDMPipeline);

  void SetDisplayNode(vtkMRMLNode* displayNode) override;
  void SetScene(vtkMRMLScene* scene) override;
  void OnRendererAdded(vtkRenderer* renderer) override;
  void OnRendererRemoved(vtkRenderer* renderer) override;
  void UpdateFromMRML() override;

  /// Display node that is shown by this pipeline.
  vtkMRMLSegmentationDisplayNode* GetSegmentationDisplayNode() const;

  /// Segmentation node that is shown by this pipeline.
  vtkMRMLSegmentationNode* GetSegmentationNode() const;

protected:
  vtkMRMLSegmentationDisplayPipeline();
  ~vtkMRMLSegmentationDisplayPipeline() override;

  void OnUpdate(vtkObject* obj, unsigned long eventId, void* callData) override;

  /// Create, remove, and update the actors of the segments.
  /// The display node and the view node are valid when this method is called. The segmentation node may be nullptr.
  /// It is not called while the scene is in batch processing mode.
  virtual void UpdateSegmentPipelines() = 0;

  /// Observe the segmentation node that is displayed by the display node.
  void UpdateSegmentationNodeObservation();

  ///@{
  /// Add/remove a prop to/from the renderer of the view.
  void AddProp(vtkProp* prop);
  void RemoveProp(vtkProp* prop);
  ///@}

  /// Set when the list of segments or their representations may have changed since the last update.
  bool SegmentsModified{ true };
  /// Set when the parent transform or the content of a representation may have changed since the last update.
  bool GeometryModified{ true };

private:
  vtkMRMLSegmentationDisplayPipeline(const vtkMRMLSegmentationDisplayPipeline&) = delete;
  void operator=(const vtkMRMLSegmentationDisplayPipeline&) = delete;

  vtkWeakPointer<vtkMRMLSegmentationNode> SegmentationNode;
  vtkWeakPointer<vtkMRMLScene> ObservedScene;
  std::vector<vtkSmartPointer<vtkProp>> Props;
};

#endif
