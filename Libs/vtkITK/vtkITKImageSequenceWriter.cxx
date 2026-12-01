/*==========================================================================

  Copyright (c) Ebatinca S.L., Las Palmas de Gran Canaria, Spain

  See COPYRIGHT.txt
  or http://www.slicer.org/copyright/copyright.txt for details.

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  This file was originally developed by Csaba Pinter, Ebatinca, funded
  by the grant GRT-00000485 of Children's Hospital of Philadelphia, USA.

==========================================================================*/

// vtkITK includes
#include "vtkITKImageIOUtilities.h"
#include "vtkITKImageSequenceWriter.h"

// VTK includes
#include <vtkCollection.h>
#include <vtkDataArray.h>
#include <vtkFloatArray.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkStreamingDemandDrivenPipeline.h>
#include <vtkVersion.h>

// VTKsys includes
#include <vtksys/SystemTools.hxx>

// ITK includes
#include <itkMetaDataDictionary.h>
#include <itkMetaDataObject.h>

// STD includes
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>

#define NRRD_DIM_MAX 16

class AttributeMapType : public std::map<std::string, std::string>
{
};
class AxisInfoMapType : public std::map<unsigned int, std::string>
{
};

vtkStandardNewMacro(vtkITKImageSequenceWriter);

namespace
{
//----------------------------------------------------------------------------
/// Get scale factor that converts a value in the specified unit to seconds.
/// Returns 0 if the unit is not a recognized time unit.
double GetTimeUnitToSecondsScale(const std::string& unit)
{
  if (unit == "s")
  {
    return 1.0;
  }
  if (unit == "ms")
  {
    return 1e-3;
  }
  if (unit == static_cast<const char*>(u8"\u00b5s") || unit == static_cast<const char*>(u8"\u03bcs") || unit == "us")
  {
    return 1e-6;
  }
  return 0.0;
}

//----------------------------------------------------------------------------
/// Get offset and spacing from a space-separated list of index values.
/// Returns false if the number of index values does not match the number of frames,
/// or index values are not numbers, or not evenly spaced in increasing order.
bool GetEvenlySpacedIndexValues(const std::string& indexValuesStr, int numberOfFrames, double& offset, double& spacing)
{
  std::vector<double> values;
  std::istringstream indexValueList(indexValuesStr);
  std::string valueStr;
  while (indexValueList >> valueStr)
  {
    char* end = nullptr;
    const double value = strtod(valueStr.c_str(), &end);
    if (end == nullptr || *end != '\0')
    {
      return false;
    }
    values.push_back(value);
  }
  if (numberOfFrames < 1 || static_cast<int>(values.size()) != numberOfFrames)
  {
    return false;
  }
  offset = values[0];
  spacing = (numberOfFrames > 1 ? values[1] - values[0] : 1.0);
  if (spacing <= 0.0)
  {
    return false;
  }
  for (int frameIndex = 0; frameIndex < numberOfFrames; ++frameIndex)
  {
    if (std::abs(values[frameIndex] - (offset + frameIndex * spacing)) > 1e-3 * spacing)
    {
      return false;
    }
  }
  return true;
}

//----------------------------------------------------------------------------
/// Write the images as a 4D image (3 spatial + 1 sequence axis) using ITK image IO.
void ITKWriteVTKImage(vtkITKImageSequenceWriter* self,
                      vtkCollection* inputImageCollection,
                      char* fileName,
                      vtkMatrix4x4* rasToIjkMatrix,
                      itk::IOPixelEnum pixelType,
                      vtkMatrix4x4* measurementFrameMatrix = nullptr,
                      int voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined)
{
  const unsigned int Dimension = 4;

  vtkNew<vtkMatrix4x4> ijkToRasMatrix;

  if (rasToIjkMatrix == nullptr)
  {
    std::cerr << "ITKWriteVTKImage: rasToIjkMatrix is null" << std::endl;
  }
  else
  {
    vtkMatrix4x4::Invert(rasToIjkMatrix, ijkToRasMatrix);
  }
  ijkToRasMatrix->Transpose();

  double outSpacing[Dimension] = { 1.0, 1.0, 1.0, 1.0 };
  for (unsigned int i = 0; i < Dimension - 1; i++)
  {
    // compute spacing
    outSpacing[i] = 0;
    for (unsigned int j = 0; j < Dimension - 1; j++)
    {
      outSpacing[i] += ijkToRasMatrix->GetElement(i, j) * ijkToRasMatrix->GetElement(i, j);
    }
    if (outSpacing[i] == 0.0)
    {
      outSpacing[i] = 1;
    }
    outSpacing[i] = sqrt(outSpacing[i]);
  }
  outSpacing[Dimension - 1] = self->GetSequenceAxisSpacing();

  // ITK image direction are in LPS space
  // convert from ijkToRas to ijkToLps
  vtkNew<vtkMatrix4x4> rasToLpsMatrix;
  rasToLpsMatrix->Identity();
  rasToLpsMatrix->SetElement(0, 0, -1);
  rasToLpsMatrix->SetElement(1, 1, -1);

  vtkNew<vtkMatrix4x4> ijkToLpsMatrix;
  vtkMatrix4x4::Multiply4x4(ijkToRasMatrix, rasToLpsMatrix, ijkToLpsMatrix);

  double outDirection[Dimension][Dimension] = { { 1.0, 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0, 0.0 }, { 0.0, 0.0, 1.0, 0.0 }, { 0.0, 0.0, 0.0, 1.0 } };
  double outOrigin[Dimension] = { 0.0, 0.0, 0.0, 0.0 };
  outOrigin[Dimension - 1] = self->GetSequenceAxisOrigin();
  for (unsigned int i = 0; i < Dimension - 1; i++)
  {
    outOrigin[i] = ijkToLpsMatrix->GetElement(3, i);
    for (unsigned int j = 0; j < Dimension - 1; j++)
    {
      outDirection[j][i] = ijkToLpsMatrix->GetElement(i, j) / outSpacing[i];
    }
  }

  // Copy all frames into a single image, with the frames stacked along the third axis
  int numberOfFrames = inputImageCollection->GetNumberOfItems();
  vtkImageData* firstImage = vtkImageData::SafeDownCast(inputImageCollection->GetItemAsObject(0));
  int* extent = firstImage->GetExtent();
  int frameDimensions[3] = { 0, 0, 0 };
  firstImage->GetDimensions(frameDimensions);
  vtkNew<vtkImageData> joinedImage;
  joinedImage->SetDimensions(frameDimensions[0], frameDimensions[1], frameDimensions[2] * numberOfFrames);
  joinedImage->AllocateScalars(firstImage->GetScalarType(), firstImage->GetNumberOfScalarComponents());
  vtkDataArray* joinedScalars = joinedImage->GetPointData()->GetScalars();
  vtkIdType frameSize = joinedScalars->GetNumberOfValues() / numberOfFrames;
  for (int imgIdx = 0; imgIdx < numberOfFrames; ++imgIdx)
  {
    vtkImageData* inputImage = vtkImageData::SafeDownCast(inputImageCollection->GetItemAsObject(imgIdx));
    int dimensions[3] = { 0, 0, 0 };
    inputImage->GetDimensions(dimensions);
    if (dimensions[0] != frameDimensions[0] || dimensions[1] != frameDimensions[1] || dimensions[2] != frameDimensions[2])
    {
      std::ostringstream msg;
      msg << "Image dimensions mismatch at frame " << imgIdx;
      throw itk::ExceptionObject(__FILE__, __LINE__, msg.str(), ITK_LOCATION);
    }
    vtkDataArray* inputScalars = inputImage->GetPointData()->GetScalars();
    if (!inputScalars || inputScalars->GetNumberOfValues() != frameSize)
    {
      std::ostringstream msg;
      msg << "Invalid scalars at frame " << imgIdx;
      throw itk::ExceptionObject(__FILE__, __LINE__, msg.str(), ITK_LOCATION);
    }
    memcpy(joinedScalars->GetVoidPointer(imgIdx * frameSize), inputScalars->GetVoidPointer(0), frameSize * joinedScalars->GetDataTypeSize());
  }

  // Switch image voxel values from RAS to LPS
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
  {
    vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(joinedImage);
  }

  // The file stores the position of the first voxel of the image extent
  double firstVoxelPosition[Dimension] = { outOrigin[0], outOrigin[1], outOrigin[2], outOrigin[3] };
  for (unsigned int i = 0; i < Dimension; i++)
  {
    for (unsigned int j = 0; j < Dimension - 1; j++)
    {
      firstVoxelPosition[i] += outDirection[i][j] * outSpacing[j] * extent[2 * j];
    }
  }

  // setup image writer
  itk::ImageIOBase::Pointer imageIO = vtkITKImageIOUtilities::CreateImageIOForWriting(fileName, self->GetImageIOClassName());
  imageIO->SetNumberOfDimensions(Dimension);
  for (unsigned int i = 0; i < Dimension; i++)
  {
    imageIO->SetDimensions(i, i < Dimension - 1 ? frameDimensions[i] : numberOfFrames);
    imageIO->SetSpacing(i, outSpacing[i]);
    imageIO->SetOrigin(i, firstVoxelPosition[i]);
    std::vector<double> axisDirection(Dimension);
    for (unsigned int j = 0; j < Dimension; j++)
    {
      axisDirection[j] = outDirection[j][i];
    }
    imageIO->SetDirection(i, axisDirection);
  }
  imageIO->SetPixelType(pixelType);
  imageIO->SetComponentType(vtkITKImageIOUtilities::GetITKComponentType(joinedImage->GetScalarType()));
  imageIO->SetNumberOfComponents(joinedImage->GetNumberOfScalarComponents());
  imageIO->SetUseCompression(self->GetUseCompression() != 0);

  // Fill in axis kinds metadata
  itk::MetaDataDictionary dictionary;
  std::string kindsKeyBase = "NRRD_kinds[";
  unsigned int axis = 0;
  for (int spatialAxis = 0; spatialAxis < 3; ++spatialAxis, ++axis)
  {
    itk::EncapsulateMetaData<std::string>(dictionary, kindsKeyBase + std::to_string(axis) + std::string("]"), "domain");
  }
  itk::EncapsulateMetaData<std::string>(dictionary, kindsKeyBase + std::to_string(axis) + std::string("]"), "list");
  // Set intent code indicating this is a transform (comes from Nifti heritage as a de facto standard)
  if (self->GetIntentCode())
  {
    itk::EncapsulateMetaData<std::string>(dictionary, "intent_code", self->GetIntentCode());
  }

  // Set axis metadata
  if (!self->GetAxisLabels()->empty())
  {
    std::string labelsKeyBase = "NRRD_labels[";
    const char* labels[NRRD_DIM_MAX] = { nullptr };
    for (unsigned int axi = 0; axi < NRRD_DIM_MAX; axi++)
    {
      if (self->GetAxisLabels()->find(axi) != self->GetAxisLabels()->end())
      {
        labels[axi] = (*self->GetAxisLabels())[axi].c_str();
        itk::EncapsulateMetaData<std::string>(dictionary, labelsKeyBase + std::to_string(axi) + std::string("]"), labels[axi]);
      }
    }
  }
  if (!self->GetAxisUnits()->empty())
  {
    std::string unitsKeyBase = "NRRD_units[";
    const char* units[NRRD_DIM_MAX] = { nullptr };
    for (unsigned int axi = 0; axi < NRRD_DIM_MAX; axi++)
    {
      if (self->GetAxisUnits()->find(axi) != self->GetAxisUnits()->end())
      {
        units[axi] = (*self->GetAxisUnits())[axi].c_str();
        itk::EncapsulateMetaData<std::string>(dictionary, unitsKeyBase + std::to_string(axi) + std::string("]"), units[axi]);
      }
    }
  }
  if (self->GetVoxelValueUnit() && strlen(self->GetVoxelValueUnit()) > 0 && joinedImage->GetNumberOfScalarComponents() > 1)
  {
    // Unit of the voxel values is stored in the "units" field of the pixel (component) axis
    itk::EncapsulateMetaData<std::string>(dictionary, "NRRD_units[pixel]", std::string(self->GetVoxelValueUnit()));
  }
  if (self->GetVoxelValueLabel() && strlen(self->GetVoxelValueLabel()) > 0 && joinedImage->GetNumberOfScalarComponents() > 1)
  {
    // Quantity of the voxel values is stored in the "labels" field of the pixel (component) axis
    itk::EncapsulateMetaData<std::string>(dictionary, "NRRD_labels[pixel]", std::string(self->GetVoxelValueLabel()));
  }

  if (measurementFrameMatrix != nullptr)
  {
    vtkITKImageWriter::WriteMeasurementFrameMatrixToMetaDataDictionary(dictionary, measurementFrameMatrix);
  }

  // Set attributes
  AttributeMapType::iterator ait;
  for (ait = self->GetAttributes()->begin(); ait != self->GetAttributes()->end(); ++ait)
  {
    // Do not set "space" as k-v. it is handled separately, and needs to be a nrrd *field*.
    if (ait->first != "space")
    {
      itk::EncapsulateMetaData<std::string>(dictionary, ait->first, ait->second);
    }
  }
  imageIO->SetMetaDataDictionary(dictionary);

  vtkITKImageIOUtilities::SetFullIORegion(imageIO);
  imageIO->SetFileName(fileName);
  imageIO->Write(joinedScalars->GetVoidPointer(0));
}

} // namespace

//----------------------------------------------------------------------------
vtkITKImageSequenceWriter::vtkITKImageSequenceWriter()
{
  this->Attributes = new AttributeMapType;
  this->AxisLabels = new AxisInfoMapType;
  this->AxisUnits = new AxisInfoMapType;
}

//----------------------------------------------------------------------------
vtkITKImageSequenceWriter::~vtkITKImageSequenceWriter()
{
  this->SetFileName(nullptr);
  this->SetImageIOClassName(nullptr);
  this->SetIntentCode(nullptr);
  this->SetVoxelValueUnit(nullptr);
  this->SetVoxelValueLabel(nullptr);

  delete this->Attributes;
  this->Attributes = nullptr;
  delete this->AxisLabels;
  this->AxisLabels = nullptr;
  delete this->AxisUnits;
  this->AxisUnits = nullptr;
}

//----------------------------------------------------------------------------
void vtkITKImageSequenceWriter::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);

  os << indent << "FileName: " << (this->FileName ? this->FileName : "(none)") << "\n";
  os << indent << "ImageIOClassName: " << (this->ImageIOClassName ? this->ImageIOClassName : "(none)") << "\n";
}

//------------------------------------------------------------------------------
int vtkITKImageSequenceWriter::FillInputPortInformation(int port, vtkInformation* info)
{
  info->Set(vtkAlgorithm::INPUT_IS_REPEATABLE(), 1);
  return this->Superclass::FillInputPortInformation(port, info);
}

//------------------------------------------------------------------------------
void vtkITKImageSequenceWriter::SetAttribute(const std::string& name, const std::string& value)
{
  if (!this->Attributes)
  {
    return;
  }

  (*this->Attributes)[name] = value;
}

//------------------------------------------------------------------------------
void vtkITKImageSequenceWriter::SetAxisLabel(unsigned int axis, const char* label)
{
  if (!this->AxisLabels)
  {
    return;
  }
  if (label)
  {
    (*this->AxisLabels)[axis] = label;
  }
  else
  {
    this->AxisLabels->erase(axis);
  }
}

//------------------------------------------------------------------------------
void vtkITKImageSequenceWriter::SetAxisUnit(unsigned int axis, const char* unit)
{
  if (!this->AxisUnits)
  {
    return;
  }
  if (unit)
  {
    (*this->AxisUnits)[axis] = unit;
  }
  else
  {
    this->AxisUnits->erase(axis);
  }
}

//------------------------------------------------------------------------------
bool vtkITKImageSequenceWriter::IsNiftiFile()
{
  return vtkITKImageWriter::IsNiftiFile(this->FileName, this->ImageIOClassName);
}

//------------------------------------------------------------------------------
void vtkITKImageSequenceWriter::UpdateNiftiSequenceAxis(int numberOfFrames)
{
  // NIfTI file format can only store evenly spaced time values along the 4th axis (ITK NIfTI writer always sets
  // the time unit to seconds) and no custom metadata. Compute spacing and origin of the sequence axis from
  // the index values and report sequence properties that cannot be stored.
  const unsigned int sequenceAxisIndex = 3;
  std::vector<std::string> lostProperties;

  AttributeMapType::iterator indexValuesIt = this->Attributes->find("axis 3 index values");
  if (indexValuesIt != this->Attributes->end())
  {
    const std::string indexName = (this->AxisLabels->count(sequenceAxisIndex) ? (*this->AxisLabels)[sequenceAxisIndex] : std::string());
    const std::string indexUnit = (this->AxisUnits->count(sequenceAxisIndex) ? (*this->AxisUnits)[sequenceAxisIndex] : std::string());
    double indexOffset = 0.0;
    double indexSpacing = 1.0;
    if (GetEvenlySpacedIndexValues(indexValuesIt->second, numberOfFrames, indexOffset, indexSpacing))
    {
      const double timeUnitToSecondsScale = GetTimeUnitToSecondsScale(indexUnit);
      if (timeUnitToSecondsScale > 0.0)
      {
        this->SequenceAxisOrigin = indexOffset * timeUnitToSecondsScale;
        this->SequenceAxisSpacing = indexSpacing * timeUnitToSecondsScale;
      }
      else
      {
        this->SequenceAxisOrigin = indexOffset;
        this->SequenceAxisSpacing = indexSpacing;
        std::ostringstream lostProperty;
        if (indexUnit.empty())
        {
          lostProperty << "Index name ('" << indexName << "') is not saved, index values will be loaded as time in seconds.";
        }
        else
        {
          lostProperty << "Index name and unit ('" << indexName << "' [" << indexUnit << "]) are not saved, index values will be loaded as time in seconds.";
        }
        lostProperties.push_back(lostProperty.str());
      }
    }
    else
    {
      lostProperties.emplace_back("Index values are not evenly spaced numbers, therefore they are not saved. Index values will be loaded as 0, 1, 2, ... seconds.");
    }
  }

  bool attributesFound = false;
  std::string dataNodeClassName;
  for (const auto& attribute : *this->Attributes)
  {
    if (attribute.first == "DataNodeClassName")
    {
      // Data node class is not stored, but it is determined from the image when reading the file
      dataNodeClassName = attribute.second;
    }
    else if (attribute.first != "axis 3 index type" && attribute.first != "axis 3 index values")
    {
      // Sequence node attribute or data node attribute (axis 3 item NNNN attributename)
      attributesFound = true;
    }
  }
  if (attributesFound)
  {
    lostProperties.emplace_back("Sequence and data node attributes are not saved.");
  }
  if (!dataNodeClassName.empty() && dataNodeClassName != "vtkMRMLScalarVolumeNode" && dataNodeClassName != "vtkMRMLVectorVolumeNode")
  {
    lostProperties.push_back("Data node type (" + dataNodeClassName + ") is not saved, data nodes will be loaded as scalar or vector volumes.");
  }

  if (!lostProperties.empty())
  {
    std::string message = "NIfTI file format cannot store all sequence properties. Use .seq.nrrd file format to save all properties.";
    for (const std::string& lostProperty : lostProperties)
    {
      message += "\n" + lostProperty;
    }
    vtkWarningMacro(<< message);
  }
}

//------------------------------------------------------------------------------
// Writes all the data from the input.
void vtkITKImageSequenceWriter::Write()
{
  this->SequenceAxisSpacing = 1.0;
  this->SequenceAxisOrigin = 0.0;

  if (!this->FileName)
  {
    vtkErrorMacro(<< "vtkITKImageSequenceWriter: Please specify a FileName");
    return;
  }

  this->UpdateInformation();

  int numberOfImputImages = this->GetNumberOfInputConnections(0);
  int inputDataType = -1;
  int inputNumberOfScalarComponents = -1;
  vtkNew<vtkCollection> inputImageCollection;
  for (int i = 0; i < numberOfImputImages; ++i)
  {
    vtkImageData* inputImage = vtkImageData::SafeDownCast(this->GetInputDataObject(0, i));
    if (inputImage == nullptr)
    {
      vtkErrorMacro(<< "vtkITKImageSequenceWriter: Invalid input object at connection " << i);
      continue;
    }
    vtkPointData* pointData = inputImage->GetPointData();
    if (pointData == nullptr)
    {
      vtkErrorMacro(<< "vtkITKImageSequenceWriter: No image to write at connection " << i);
      continue;
    }
    int currentInputDataType = pointData->GetScalars()   ? pointData->GetScalars()->GetDataType()
                               : pointData->GetTensors() ? pointData->GetTensors()->GetDataType()
                               : pointData->GetVectors() ? pointData->GetVectors()->GetDataType()
                               : pointData->GetNormals() ? pointData->GetNormals()->GetDataType()
                                                         : 0;
    if (inputDataType == -1)
    {
      inputDataType = currentInputDataType;
    }
    else if (currentInputDataType != inputDataType)
    {
      vtkErrorMacro(<< "vtkITKImageSequenceWriter: Data type mismatch at connection " << i << ". Skipping connection.");
      continue;
    }
    int currentInputNumberOfScalarComponents = pointData->GetScalars()   ? pointData->GetScalars()->GetNumberOfComponents()
                                               : pointData->GetTensors() ? pointData->GetTensors()->GetNumberOfComponents()
                                               : pointData->GetVectors() ? pointData->GetVectors()->GetNumberOfComponents()
                                               : pointData->GetNormals() ? pointData->GetNormals()->GetNumberOfComponents()
                                                                         : 0;
    if (inputNumberOfScalarComponents == -1)
    {
      inputNumberOfScalarComponents = currentInputNumberOfScalarComponents;
    }
    else if (currentInputNumberOfScalarComponents != inputNumberOfScalarComponents)
    {
      vtkErrorMacro(<< "vtkITKImageSequenceWriter: Number of components mismatch at connection " << i << ". Skipping connection.");
      continue;
    }

    inputImageCollection->AddItem(inputImage);
  }

  if (this->GetOutputInformation(0))
  {
    this->GetOutputInformation(0)->Set( //
      vtkStreamingDemandDrivenPipeline::UPDATE_EXTENT(),
      this->GetOutputInformation(0)->Get(vtkStreamingDemandDrivenPipeline::WHOLE_EXTENT()),
      6);
  }

  if (this->IsNiftiFile())
  {
    this->UpdateNiftiSequenceAxis(inputImageCollection->GetNumberOfItems());
  }

  int voxelVectorType = this->GetVoxelVectorType();
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
  {
    if (inputNumberOfScalarComponents != 3)
    {
      vtkWarningMacro(<< "vtkITKImageWriter: VoxelVectorType is set to Spatial or SpatialCovariant, but the input image does not have 3 scalar components.");
      voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
    }
  }
  if (this->IsNiftiFile())
  {
    if ((voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGB || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGBA) //
        && inputDataType != VTK_UNSIGNED_CHAR)
    {
      // NIfTI file format can only store color images with unsigned char components (RGB24 and RGBA32 data types)
      vtkWarningMacro(<< "NIfTI file format can only store color images with unsigned char components."
                      << " The image is saved as a vector image, the color voxel type is not saved.");
      voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
    }
    const bool isDisplacementField = (this->IntentCode && strcmp(this->IntentCode, "1006") == 0);
    if ((voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial && !isDisplacementField) //
        || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
    {
      // NIfTI file format can only store spatial vectors as displacement vectors (intent code 1006).
      // Other spatial vectors are saved without coordinate system conversion (in RAS).
      vtkWarningMacro(<< "NIfTI file format can only store spatial vectors as displacement vectors."
                      << " The image is saved as a vector image, the spatial voxel type is not saved.");
      voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
    }
  }
  vtkSmartPointer<vtkMatrix4x4> measurementFrameMatrix;
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
  {
    if (!measurementFrameMatrix)
    {
      // Set measurement frame matrix to indicate that the vector is spatial.
      measurementFrameMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
    }
  }

  // Get ITK pixel type
  itk::IOPixelEnum pixelType = itk::IOPixelEnum::SCALAR;
  if (inputNumberOfScalarComponents == 1)
  {
    pixelType = itk::IOPixelEnum::SCALAR;
  }
  else if (inputNumberOfScalarComponents == 2)
  {
    pixelType = itk::IOPixelEnum::VECTOR;
  }
  else if (inputNumberOfScalarComponents == 3)
  {
    if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGB)
    {
      pixelType = itk::IOPixelEnum::RGB;
    }
    else if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
    {
      // Covariant spatial vector (such as gradient field)
      pixelType = itk::IOPixelEnum::COVARIANTVECTOR;
    }
    else
    {
      // Displacement field or other 3-component contravariant vector image (such as velocity vector field)
      pixelType = itk::IOPixelEnum::VECTOR;
    }
  }
  else if (inputNumberOfScalarComponents == 4)
  {
    pixelType = (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGBA) ? itk::IOPixelEnum::RGBA : itk::IOPixelEnum::VECTOR;
  }
  else
  {
    vtkErrorMacro(<< "Can only export 1, 2, 3, or 4 component images, current image has " << inputNumberOfScalarComponents << " components");
    return;
  }
  if (vtkITKImageIOUtilities::GetITKComponentType(inputDataType) == itk::IOComponentEnum::UNKNOWNCOMPONENTTYPE)
  {
    vtkErrorMacro(<< "Execute: Unknown output ScalarType " << inputDataType);
    return;
  }

  try
  {
    ITKWriteVTKImage(this, inputImageCollection, this->GetFileName(), this->RasToIJKMatrix, pixelType, measurementFrameMatrix, voxelVectorType);
  }
  catch (itk::ExceptionObject& exception)
  {
    vtkErrorMacro("Failed to write image: " << exception.GetDescription());
    return;
  }
}
