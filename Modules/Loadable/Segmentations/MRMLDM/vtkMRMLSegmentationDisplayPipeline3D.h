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

#ifndef __vtkMRMLSegmentationDisplayPipeline3D_h
#define __vtkMRMLSegmentationDisplayPipeline3D_h

#include "vtkMRMLSegmentationDisplayPipeline.h"

// STD includes
#include <string>

class vtkProp;

/// \brief Displays a segmentation in a 3D view.
///
/// Segments are shown as surfaces if the 3D display representation is poly data.
/// If the 3D display representation is binary labelmap then segments are rendered directly from the labelmap.
class VTK_SLICER_SEGMENTATIONS_MODULE_MRMLDISPLAYABLEMANAGER_EXPORT vtkMRMLSegmentationDisplayPipeline3D : public vtkMRMLSegmentationDisplayPipeline
{
public:
  static vtkMRMLSegmentationDisplayPipeline3D* New();
  vtkTypeMacro(vtkMRMLSegmentationDisplayPipeline3D, vtkMRMLSegmentationDisplayPipeline);

  /// Get ID of the segment that is displayed by the prop.
  /// \return Empty string if the prop does not belong to this pipeline.
  std::string GetSegmentIDForProp(vtkProp* prop);

  /// Get ID of the pickable segment that is shown as binary labelmap at the specified world position.
  /// \return Empty string if no segment is found.
  std::string GetLabelmapSegmentIDAtPosition(const double ras[3]);

protected:
  vtkMRMLSegmentationDisplayPipeline3D();
  ~vtkMRMLSegmentationDisplayPipeline3D() override;

  void UpdateSegmentPipelines() override;

private:
  vtkMRMLSegmentationDisplayPipeline3D(const vtkMRMLSegmentationDisplayPipeline3D&) = delete;
  void operator=(const vtkMRMLSegmentationDisplayPipeline3D&) = delete;

  class vtkInternal;
  vtkInternal* Internal;
  friend class vtkInternal;
};

#endif
