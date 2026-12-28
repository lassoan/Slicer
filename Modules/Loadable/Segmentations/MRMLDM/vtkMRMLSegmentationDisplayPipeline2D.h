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

#ifndef __vtkMRMLSegmentationDisplayPipeline2D_h
#define __vtkMRMLSegmentationDisplayPipeline2D_h

#include "vtkMRMLSegmentationDisplayPipeline.h"

class vtkDoubleArray;
class vtkStringArray;

/// \brief Displays a segmentation in a slice view, as labelmaps or contour lines.
class VTK_SLICER_SEGMENTATIONS_MODULE_MRMLDISPLAYABLEMANAGER_EXPORT vtkMRMLSegmentationDisplayPipeline2D : public vtkMRMLSegmentationDisplayPipeline
{
public:
  static vtkMRMLSegmentationDisplayPipeline2D* New();
  vtkTypeMacro(vtkMRMLSegmentationDisplayPipeline2D, vtkMRMLSegmentationDisplayPipeline);

  /// Get list of segments visible at selected position.
  /// segmentValues is optional, if not nullptr then it returns value for each segment for fractional representations
  void GetVisibleSegmentsForPosition(double ras[3], vtkStringArray* segmentIDs, vtkDoubleArray* segmentValues = nullptr);

protected:
  vtkMRMLSegmentationDisplayPipeline2D();
  ~vtkMRMLSegmentationDisplayPipeline2D() override;

  void UpdateSegmentPipelines() override;

private:
  vtkMRMLSegmentationDisplayPipeline2D(const vtkMRMLSegmentationDisplayPipeline2D&) = delete;
  void operator=(const vtkMRMLSegmentationDisplayPipeline2D&) = delete;

  class vtkInternal;
  vtkInternal* Internal;
  friend class vtkInternal;
};

#endif
