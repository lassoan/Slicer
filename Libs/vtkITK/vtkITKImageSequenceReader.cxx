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

// VTKITK includes
#include "vtkITKImageSequenceReader.h"
#include "vtkITKArchetypeImageSeriesReader.h"
#include "vtkITKImageIOUtilities.h"

// VTK includes
#include <vtkErrorCode.h>
#include "vtkImageExtractComponents.h"
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkSmartPointer.h>
#include <vtkStreamingDemandDrivenPipeline.h>

// ITK includes
#include "itkMetaDataObject.h"
#include "itkNiftiImageIO.h"
#include "itkNrrdImageIO.h"
#include "itkVectorIndexSelectionCastImageFilter.h"

// STD includes
#include <algorithm> // for std::min
#include <cstdlib>   // for atoi
#include <cstring>   // for strcmp
#include <iostream>
#include <sstream>
#include <iomanip> // for std::setw and std::setfill

#define KEY_PREFIX "NRRD_"

vtkStandardNewMacro(vtkITKImageSequenceReader);

//----------------------------------------------------------------------------
class vtkITKImageSequenceReader::vtkInternal
{
public:
  vtkInternal(vtkITKImageSequenceReader* external)
    : External(external)
  {
  }

  /// Read NRRD file header. The sequence axis is determined from axis kinds.
  /// Returns the index of the sequence axis, -1 in case of an error.
  int ReadNrrdImageInformation(itk::NrrdImageIO* imageIO);

  /// Read NIfTI file header. The sequence frames are stored along the 4th image axis.
  /// Returns the index of the sequence axis, -1 in case of an error.
  int ReadNiftiImageInformation(itk::NiftiImageIO* imageIO);

  vtkITKImageSequenceReader* External;
};

//----------------------------------------------------------------------------
vtkITKImageSequenceReader::vtkITKImageSequenceReader()
{
  this->Internal = new vtkInternal(this);
}

//----------------------------------------------------------------------------
vtkITKImageSequenceReader::~vtkITKImageSequenceReader()
{
  delete this->Internal;
  this->Internal = nullptr;
  if (RasToIjkMatrix)
  {
    this->RasToIjkMatrix->Delete();
    this->RasToIjkMatrix = nullptr;
  }
}

//----------------------------------------------------------------------------
void vtkITKImageSequenceReader::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);

  os << indent << "Header key/value pairs:\n";
  for (std::map<std::string, std::string>::iterator it = HeaderKeyValueMap.begin(); it != HeaderKeyValueMap.end(); ++it)
  {
    os << indent.GetNextIndent() << it->first << ": " << it->second << "\n";
  }
  os << indent << "Axis labels:\n";
  for (std::map<unsigned int, std::string>::iterator it = AxisLabels.begin(); it != AxisLabels.end(); ++it)
  {
    os << indent.GetNextIndent() << "Axis " << it->first << ": " << it->second << "\n";
  }
  os << indent << "Axis units:\n";
  for (std::map<unsigned int, std::string>::iterator it = AxisUnits.begin(); it != AxisUnits.end(); ++it)
  {
    os << indent.GetNextIndent() << "Axis " << it->first << ": " << it->second << "\n";
  }
  os << indent << "RasToIjkMatrix:\n";
  if (this->RasToIjkMatrix)
  {
    this->RasToIjkMatrix->PrintSelf(os, indent.GetNextIndent());
  }
  else
  {
    os << indent.GetNextIndent() << "(none)\n";
  }
}

//----------------------------------------------------------------------------
const std::map<std::string, std::string> vtkITKImageSequenceReader::GetHeaderKeysMap()
{
  return this->HeaderKeyValueMap;
}

//----------------------------------------------------------------------------
const std::vector<std::string> vtkITKImageSequenceReader::GetHeaderKeysVector()
{
  std::vector<std::string> keys;
  for (std::map<std::string, std::string>::iterator it = HeaderKeyValueMap.begin(); it != HeaderKeyValueMap.end(); ++it)
  {
    keys.push_back(it->first);
  }
  return keys;
}

//----------------------------------------------------------------------------
const char* vtkITKImageSequenceReader::GetHeaderValue(const char* key)
{
  std::map<std::string, std::string>::iterator it = HeaderKeyValueMap.find(key);
  if (it != HeaderKeyValueMap.end())
  {
    return (it->second.c_str());
  }
  else
  {
    return nullptr;
  }
}

//----------------------------------------------------------------------------
const char* vtkITKImageSequenceReader::GetAxisLabel(unsigned int axis)
{
  if (this->AxisLabels.find(axis) == this->AxisLabels.end())
  {
    return nullptr;
  }
  return this->AxisLabels[axis].c_str();
}

//----------------------------------------------------------------------------
const char* vtkITKImageSequenceReader::GetAxisUnit(unsigned int axis)
{
  if (this->AxisUnits.find(axis) == this->AxisUnits.end())
  {
    return nullptr;
  }
  return this->AxisUnits[axis].c_str();
}

//----------------------------------------------------------------------------
std::string vtkITKImageSequenceReader::FormatSequenceItemMetadataKey(unsigned int axisIndex, unsigned int frameIndex, const std::string& attributeName)
{
  // Metadata key format: "axis 3 item 0025 attributename"
  // Leading zeros are used in the item index because ITK sorts custom attributes alphabetically.
  std::stringstream ssAttributeKey;
  ssAttributeKey << "axis " << axisIndex << " item " << std::setw(4) << std::setfill('0') << frameIndex << " " << attributeName;
  return ssAttributeKey.str();
}

//----------------------------------------------------------------------------
bool vtkITKImageSequenceReader::ParseSequenceItemMetadataKey(const std::string& key, //
                                                             unsigned int& axisIndex,
                                                             unsigned int& frameIndex,
                                                             std::string& attributeName)
{
  // Check if this is a frame attribute (format: "axis M item NNNN attributename")
  const std::string axisItemPattern = "axis ";
  if (key.compare(0, axisItemPattern.size(), axisItemPattern) != 0)
  {
    return false;
  }

  size_t itemPos = key.find(" item ");
  if (itemPos == std::string::npos)
  {
    return false;
  }

  // Parse axis index
  std::string axisIndexStr = key.substr(axisItemPattern.size(), itemPos - axisItemPattern.size());
  std::istringstream axisIss(axisIndexStr);
  if (!(axisIss >> axisIndex))
  {
    return false;
  }

  // Parse frame index and attribute name
  size_t frameStartPos = itemPos + 6; // Length of " item "
  size_t spacePos = key.find(' ', frameStartPos);
  if (spacePos == std::string::npos)
  {
    return false;
  }

  std::string frameIndexStr = key.substr(frameStartPos, spacePos - frameStartPos);
  attributeName = key.substr(spacePos + 1);

  // Convert frame index string to integer
  std::istringstream frameIss(frameIndexStr);
  if (!(frameIss >> frameIndex))
  {
    return false;
  }

  return true;
}

//----------------------------------------------------------------------------
bool vtkITKImageSequenceReader::ParseAndStoreSequenceItemMetadata(const std::string& key,
                                                                  const char* attributeValue,
                                                                  std::vector<std::string>& attributeNames,
                                                                  std::vector<std::vector<std::string>>& frameAttributeValues)
{
  if (!attributeValue)
  {
    return false;
  }

  unsigned int axisIndex, frameIndex;
  std::string attributeName;

  if (!ParseSequenceItemMetadataKey(key, axisIndex, frameIndex, attributeName))
  {
    return false;
  }

  // Find or add attribute name
  size_t attributeNameIndex = 0;
  for (attributeNameIndex = 0; attributeNameIndex < attributeNames.size(); ++attributeNameIndex)
  {
    if (attributeNames[attributeNameIndex] == attributeName)
    {
      break;
    }
  }
  if (attributeNameIndex == attributeNames.size())
  {
    // New attribute name
    attributeNames.push_back(attributeName);
    frameAttributeValues.resize(attributeNames.size());
  }

  // Ensure the frame attribute values vector is large enough
  if (frameAttributeValues[attributeNameIndex].size() <= frameIndex)
  {
    frameAttributeValues[attributeNameIndex].resize(frameIndex + 1);
  }
  frameAttributeValues[attributeNameIndex][frameIndex] = attributeValue;

  return true;
}

//----------------------------------------------------------------------------
void vtkITKExecuteDataFromFile(vtkITKImageSequenceReader* self, std::vector<vtkSmartPointer<vtkImageData>>& images, int listDimIdx, itk::ImageIOBase* imageIO, int voxelVectorType)
{
  if (listDimIdx < 0)
  {
    vtkErrorWithObjectMacro(self, "vtkITKImageSequenceReader::vtkITKExecuteDataFromFile failed: invalid listDimIdx value " << listDimIdx);
    images.clear();
    return;
  }

  // The image is read using the image IO directly (instead of itk::ImageFileReader)
  // to avoid compiling the reader for each pixel type.
  imageIO->SetFileName(self->GetFileName());
  imageIO->ReadImageInformation();

  const unsigned int ImageDimension = imageIO->GetNumberOfDimensions();
  const int scalarType = vtkITKImageIOUtilities::GetVTKScalarType(imageIO->GetComponentType());
  const int numberOfComponents = imageIO->GetNumberOfComponents();

  // Get image geometry (same way as itk::ImageFileReader)
  std::vector<vtkIdType> size(ImageDimension);
  std::vector<double> spacing(ImageDimension);
  std::vector<double> origin(ImageDimension);
  std::vector<std::vector<double>> direction(ImageDimension, std::vector<double>(ImageDimension)); // direction[row][column]
  vtkIdType numberOfPixels = 1;
  for (unsigned int i = 0; i < ImageDimension; i++)
  {
    size[i] = imageIO->GetDimensions(i);
    numberOfPixels *= size[i];
    spacing[i] = imageIO->GetSpacing(i);
    origin[i] = imageIO->GetOrigin(i);
    std::vector<double> axis = imageIO->GetDirection(i);
    for (unsigned int j = 0; j < ImageDimension; j++)
    {
      direction[j][i] = (j < axis.size()) ? axis[j] : (i == j ? 1.0 : 0.0);
    }
    // Spacing is expected to be positive. If negative, flip image direction along this axis.
    if (spacing[i] < 0)
    {
      spacing[i] = -spacing[i];
      for (unsigned int j = 0; j < ImageDimension; j++)
      {
        direction[j][i] = -direction[j][i];
      }
    }
  }

  // Read the entire image
  vtkSmartPointer<vtkDataArray> imageScalars = vtk::TakeSmartPointer(vtkDataArray::CreateDataArray(scalarType));
  imageScalars->SetNumberOfComponents(numberOfComponents);
  imageScalars->SetNumberOfTuples(numberOfPixels);
  vtkITKImageIOUtilities::SetFullIORegion(imageIO);
  imageIO->Read(imageScalars->GetVoidPointer(0));

  // Get IJK to LPS matrix of a frame from the image axes that are not the sequence axis.
  // If frames are 2D images (2D+t sequence) then they are stored as single-slice 3D volumes,
  // with the slice axis orthogonal to the image plane and unit spacing (same as for 2D images
  // read by vtkITKArchetypeImageSeriesReader).
  vtkNew<vtkMatrix4x4> ijkToLpsMatrix;
  const unsigned int spaceDim = std::min(ImageDimension, 3u);
  int frameAxis = 0;
  for (unsigned int imageAxis = 0; imageAxis < ImageDimension && frameAxis < 3; imageAxis++)
  {
    if (static_cast<int>(imageAxis) == listDimIdx)
    {
      continue;
    }
    double axisSpacing = spacing[imageAxis];
    for (unsigned int j = 0; j < 3; j++)
    {
      ijkToLpsMatrix->SetElement(j, frameAxis, j < spaceDim ? axisSpacing * direction[j][imageAxis] : 0.0);
    }
    frameAxis++;
  }
  for (unsigned int j = 0; j < 3; j++)
  {
    ijkToLpsMatrix->SetElement(j, 3, j < spaceDim ? origin[j] : 0.0);
  }
  if (frameAxis == 2)
  {
    double axis0[3] = { ijkToLpsMatrix->GetElement(0, 0), ijkToLpsMatrix->GetElement(1, 0), ijkToLpsMatrix->GetElement(2, 0) };
    double axis1[3] = { ijkToLpsMatrix->GetElement(0, 1), ijkToLpsMatrix->GetElement(1, 1), ijkToLpsMatrix->GetElement(2, 1) };
    double axis2[3] = { 0.0, 0.0, 1.0 };
    vtkMath::Cross(axis0, axis1, axis2);
    if (vtkMath::Normalize(axis2) == 0.0)
    {
      axis2[0] = 0.0;
      axis2[1] = 0.0;
      axis2[2] = 1.0;
    }
    for (unsigned int j = 0; j < 3; j++)
    {
      ijkToLpsMatrix->SetElement(j, 2, axis2[j]);
    }
  }

  // Transform from LPS to RAS
  vtkNew<vtkMatrix4x4> lpsToRasMatrix;
  lpsToRasMatrix->SetElement(0, 0, -1);
  lpsToRasMatrix->SetElement(1, 1, -1);

  vtkNew<vtkMatrix4x4> ijkToRasMatrix;
  vtkMatrix4x4::Multiply4x4(lpsToRasMatrix, ijkToLpsMatrix, ijkToRasMatrix);

  vtkNew<vtkMatrix4x4> rasToIjkMatrix;
  vtkMatrix4x4::Invert(ijkToRasMatrix, rasToIjkMatrix);
  self->SetRasToIjkMatrix(rasToIjkMatrix);

  // Get frame geometry (same way as itk::ExtractImageFilter with DirectionCollapseToSubmatrix)
  int frameSize[3] = { 1, 1, 1 };
  double frameSpacing[3] = { 1.0, 1.0, 1.0 };
  double frameOrigin[3] = { 0.0, 0.0, 0.0 };
  double frameDirection[3][3] = { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };
  frameAxis = 0;
  for (unsigned int imageAxis = 0; imageAxis < ImageDimension; imageAxis++)
  {
    if (static_cast<int>(imageAxis) == listDimIdx)
    {
      continue;
    }
    frameSize[frameAxis] = size[imageAxis];
    frameSpacing[frameAxis] = spacing[imageAxis];
    frameOrigin[frameAxis] = origin[imageAxis];
    int frameAxis2 = 0;
    for (unsigned int imageAxis2 = 0; imageAxis2 < ImageDimension; imageAxis2++)
    {
      if (static_cast<int>(imageAxis2) != listDimIdx)
      {
        frameDirection[frameAxis][frameAxis2] = direction[imageAxis][imageAxis2];
        frameAxis2++;
      }
    }
    frameAxis++;
  }

  self->SetNumberOfFrames(size[listDimIdx]);
  images.clear();

  if (vtkMath::Determinant3x3(frameDirection) == 0.0)
  {
    throw itk::ExceptionObject(__FILE__, __LINE__, "Invalid submatrix extracted for collapsed direction.", ITK_LOCATION);
  }

  // Voxels of a frame are stored in chunks: each chunk contains all voxels of the axes before the sequence axis,
  // and chunks of a frame follow each other with a stride of (number of frames * chunk size).
  vtkIdType chunkSize = numberOfComponents * imageScalars->GetDataTypeSize();
  for (int i = 0; i < listDimIdx; i++)
  {
    chunkSize *= size[i];
  }
  vtkIdType numberOfChunks = 1;
  for (unsigned int i = listDimIdx + 1; i < ImageDimension; i++)
  {
    numberOfChunks *= size[i];
  }
  const char* imageBuffer = static_cast<const char*>(imageScalars->GetVoidPointer(0));

  for (unsigned int frameIndex = 0; frameIndex < self->GetNumberOfFrames(); frameIndex++)
  {
    vtkSmartPointer<vtkImageData> cachedImage = vtkSmartPointer<vtkImageData>::New();
    cachedImage->SetExtent(0, frameSize[0] - 1, 0, frameSize[1] - 1, 0, frameSize[2] - 1);
    cachedImage->SetSpacing(frameSpacing);
    cachedImage->SetOrigin(frameOrigin);
    cachedImage->SetDirectionMatrix(frameDirection[0][0],
                                    frameDirection[0][1],
                                    frameDirection[0][2], //
                                    frameDirection[1][0],
                                    frameDirection[1][1],
                                    frameDirection[1][2], //
                                    frameDirection[2][0],
                                    frameDirection[2][1],
                                    frameDirection[2][2]);
    cachedImage->AllocateScalars(scalarType, numberOfComponents);
    cachedImage->GetPointData()->GetScalars()->SetName("scalars");
    char* frameBuffer = static_cast<char*>(cachedImage->GetScalarPointer());
    for (vtkIdType chunkIndex = 0; chunkIndex < numberOfChunks; chunkIndex++)
    {
      memcpy(frameBuffer + chunkIndex * chunkSize, imageBuffer + (chunkIndex * size[listDimIdx] + frameIndex) * chunkSize, chunkSize);
    }

    if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
    {
      vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(cachedImage);
    }

    images.push_back(cachedImage);
  }
}

//----------------------------------------------------------------------------
int vtkITKImageSequenceReader::vtkInternal::ReadNrrdImageInformation(itk::NrrdImageIO* imageIO)
{
  imageIO->SetAxesReorderToUseNonListRangeAxisAsPixel();
  imageIO->SetFileName(this->External->GetFileName());
  imageIO->ReadImageInformation(); // Read only the header information

  // Backward-compatibility for legacy NRRD writers:
  // Some 3D+t sequences were encoded with kinds = {vector, domain, domain, domain},
  // i.e., no "list" axis. In these files the leading "vector" axis does not represent
  // per-voxel components, but the temporal/range axis (frames).
  //
  // If no axis of kind "list" is present but a "vector" axis is present
  // (i.e., the image reports multiple scalar components), interpret the data
  // as a sequence of scalar volumes by forcing scalar pixels
  // (AxesReorderToUseScalarPixel) and re-reading the header. This preserves
  // the intended 3D+t semantics and avoids crashes.
  bool foundListAxis = false;
  {
    itk::MetaDataDictionary thisDic = imageIO->GetMetaDataDictionary();
    std::vector<std::string> keys = thisDic.GetKeys();
    const unsigned int baseDim = (imageIO->GetNumberOfComponents() > 1 ? 1 : 0);
    const std::string nrrdKindsPrefix = std::string(KEY_PREFIX) + "kinds";
    for (std::vector<std::string>::const_iterator keyIt = keys.begin(); keyIt != keys.end(); ++keyIt)
    {
      if (!strncmp(nrrdKindsPrefix.c_str(), keyIt->c_str(), nrrdKindsPrefix.size()))
      {
        // Key is one of NRRD_kinds[0], NRRD_kinds[1], ...
        unsigned int axi = -1;
        if ((sscanf(keyIt->c_str() + nrrdKindsPrefix.size(), "[%u]", &axi) == 1) && (axi < imageIO->GetNumberOfDimensions() + baseDim))
        {
          std::string value;
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          if (value == "list")
          {
            foundListAxis = true;
            break;
          }
        }
      }
    }
    if (!foundListAxis && (imageIO->GetNumberOfComponents() > 1))
    {
      // No list axis found but there are multiple scalar components.
      // Let's interpret this image as a series of scalar volumes.
      imageIO->SetAxesReorderToUseScalarPixel();
      imageIO->ReadImageInformation(); // Read only the header information
    }
  }

  // Read the relevant header information
  itk::MetaDataDictionary thisDic = imageIO->GetMetaDataDictionary();
  std::vector<std::string> keys = thisDic.GetKeys();
  unsigned int baseDim = (imageIO->GetNumberOfComponents() > 1 ? 1 : 0);
  std::map<unsigned int, std::string> axisKinds;
  for (std::vector<std::string>::const_iterator keyIt = keys.begin(); keyIt != keys.end(); ++keyIt)
  {
    // Check for NRRD specific keys
    std::string value;
    unsigned int axi = -1;
    if (!strncmp(KEY_PREFIX, keyIt->c_str(), strlen(KEY_PREFIX)))
    {
      const char* keyField = keyIt->c_str() + strlen(KEY_PREFIX);
      if (!strncmp(keyField, "kinds", strlen("kinds")))
      {
        if ((sscanf(keyField + strlen("kinds"), "[%u]", &axi) == 1) && (axi < imageIO->GetNumberOfDimensions() + baseDim))
        {
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          axisKinds[axi] = value;
        }
      }
      else if (!strncmp(keyField, "labels", strlen("labels")))
      {
        if ((sscanf(keyField + strlen("labels"), "[%u]", &axi) == 1) && (axi < imageIO->GetNumberOfDimensions() + baseDim))
        {
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          this->External->AxisLabels[axi] = value;
        }
        else if (!strcmp(keyField + strlen("labels"), "[pixel]"))
        {
          // Label of the pixel (component) axis: the quantity of the voxel values
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          this->External->VoxelValueLabel = value;
        }
      }
      else if (!strncmp(keyField, "units", strlen("units")))
      {
        if ((sscanf(keyField + strlen("units"), "[%u]", &axi) == 1) && (axi < imageIO->GetNumberOfDimensions() + baseDim))
        {
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          this->External->AxisUnits[axi] = value;
        }
        else if (!strcmp(keyField + strlen("units"), "[pixel]"))
        {
          // Units of the pixel (component) axis: the unit of the voxel values
          itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
          this->External->VoxelValueUnit = value;
        }
      }
    }
    else
    {
      // Read pre-defined keys for NRRDs in ITK
      itk::ExposeMetaData<std::string>(thisDic, *keyIt, value);
      if (!(*keyIt).compare("RangeAxisLabel"))
      {
        this->External->SequenceAxisLabel = value;
      }
      else if (!(*keyIt).compare("RangeAxisUnit"))
      {
        this->External->SequenceAxisUnit = value;
      }
      else if (!(*keyIt).compare("ITK_InputFilterName"))
      {
        continue; // There is always a key "ITK_InputFilterName" in the header, skip it
      }
      else // Free-form key/value pairs
      {
        this->External->HeaderKeyValueMap[keyIt->c_str()] = value;
      }
    }
  } // For all keys in the metadata dictionary

  // Identify the sequence (range) axis:
  // Prefer the first axis with kind "list". If none exists, fall back to the first
  // axis with kind "vector" (legacy files that mislabeled the range axis as "vector").
  // Note: this fallback only applies when a proper "list" axis is absent.
  int listDim{ -1 };
  for (unsigned int axisIndex = 0; axisIndex < imageIO->GetNumberOfDimensions(); ++axisIndex)
  {
    // "list" kind is always accepted, "vector" is only accepted if there is no "list" kind
    if (axisKinds[axisIndex] == "list" || (!foundListAxis && (axisKinds[axisIndex] == "vector")))
    {
      listDim = axisIndex;
      break;
    }
  }
  if (listDim < 0 && imageIO->GetNumberOfDimensions() == 4)
  {
    // No list or vector kind axis, but the image has 4 dimensions (for example, all axes are "domain" kind).
    // Such an image cannot be read as a 3D volume, therefore it is interpreted as a sequence
    // with frames along the last axis (same as for file formats that do not store axis kinds, such as NIfTI).
    listDim = 3;
  }
  if (listDim < 0)
  {
    vtkErrorWithObjectMacro(this->External, "Could not find list kind axis in image file");
    this->External->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
    return -1;
  }

  if (imageIO->GetNumberOfDimensions() > 4)
  {
    vtkErrorWithObjectMacro(this->External,
                            "Image reading failed: images up to 5 dimensions (1 pixel component, 3 domain, 1 list) are supported."
                              << " This image has " << imageIO->GetNumberOfDimensions() + baseDim << " dimensions.");
    this->External->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
    return -1;
  }

  // Set SequenceAxisLabel and SequenceAxisUnit from AxisLabels and AxisUnits, respectively,
  // if the frames are stored in the dimensions instead of the components
  this->External->SequenceAxisLabel = this->External->AxisLabels[listDim];
  this->External->SequenceAxisUnit = this->External->AxisUnits[listDim];

  return listDim;
}

//----------------------------------------------------------------------------
int vtkITKImageSequenceReader::vtkInternal::ReadNiftiImageInformation(itk::NiftiImageIO* imageIO)
{
  imageIO->SetFileName(this->External->GetFileName());
  imageIO->ReadImageInformation(); // Read only the header information

  // NIfTI files do not store axis kind information, the frames are stored along the 4th image axis
  if (imageIO->GetNumberOfDimensions() != 4)
  {
    vtkErrorWithObjectMacro(this->External,
                            "Image reading failed: image with 4 dimensions (3 spatial, 1 sequence) is expected." << " This image has " << imageIO->GetNumberOfDimensions()
                                                                                                                 << " dimensions.");
    this->External->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
    return -1;
  }
  const int listDim = 3;

  // NIfTI files store the unit of the 4th axis in the temporal bits of the xyzt_units field,
  // the spacing in pixdim[4], and the offset in toffset. The 4th axis is time for time units
  // (s, ms, us) and a spectral axis for Hz, ppm, rad/s units. If the unit is known then axis values
  // are used as index values, otherwise index values are left unset, which means frame index will be used.
  std::string xyztUnitsStr;
  if (itk::ExposeMetaData<std::string>(imageIO->GetMetaDataDictionary(), "xyzt_units", xyztUnitsStr))
  {
    std::string indexName;
    std::string indexUnit;
    // ITK converts spacing and offset to seconds for time units (see itk::NiftiImageIO),
    // this scale converts them back to the unit specified in the file.
    double itkToFileUnitScale = 1.0;
    const int unitCode = atoi(xyztUnitsStr.c_str()) & 0x38; // XYZT_TO_TIME
    switch (unitCode)
    {
      case 8: // NIFTI_UNITS_SEC
        indexName = "time";
        indexUnit = "s";
        break;
      case 16: // NIFTI_UNITS_MSEC
        indexName = "time";
        indexUnit = "ms";
        itkToFileUnitScale = 1e3;
        break;
      case 24: // NIFTI_UNITS_USEC
        indexName = "time";
        indexUnit = "us";
        itkToFileUnitScale = 1e6;
        break;
      case 32: // NIFTI_UNITS_HZ
        indexName = "frequency";
        indexUnit = "Hz";
        break;
      case 40: // NIFTI_UNITS_PPM
        indexName = "chemical shift";
        indexUnit = "ppm";
        break;
      case 48: // NIFTI_UNITS_RADS
        indexName = "frequency";
        indexUnit = "rad/s";
        break;
      default: // NIFTI_UNITS_UNKNOWN
        break;
    }
    const double spacing = imageIO->GetSpacing(listDim) * itkToFileUnitScale;
    if (!indexUnit.empty() && spacing > 0.0)
    {
      const double offset = imageIO->GetOrigin(listDim) * itkToFileUnitScale;
      std::ostringstream indexValues;
      for (unsigned int frameIndex = 0; frameIndex < imageIO->GetDimensions(listDim); ++frameIndex)
      {
        if (frameIndex > 0)
        {
          indexValues << " ";
        }
        indexValues << offset + frameIndex * spacing;
      }
      this->External->SequenceAxisLabel = indexName;
      this->External->SequenceAxisUnit = indexUnit;
      this->External->HeaderKeyValueMap["axis 3 index type"] = "numeric";
      this->External->HeaderKeyValueMap["axis 3 index values"] = indexValues.str();
    }
  }

  return listDim;
}

//----------------------------------------------------------------------------
bool vtkITKImageSequenceReader::IsImageSequenceFile(const char* fileName)
{
  if (fileName == nullptr)
  {
    return false;
  }
  try
  {
    // Only NRRD and NIfTI file formats are supported
    itk::ImageIOBase::Pointer imageIO;
    itk::NrrdImageIO::Pointer nrrdImageIO = itk::NrrdImageIO::New();
    itk::NiftiImageIO::Pointer niftiImageIO = itk::NiftiImageIO::New();
    if (nrrdImageIO->CanReadFile(fileName))
    {
      imageIO = nrrdImageIO;
    }
    else if (niftiImageIO->CanReadFile(fileName))
    {
      imageIO = niftiImageIO;
    }
    else
    {
      return false;
    }
    imageIO->SetFileName(fileName);
    imageIO->ReadImageInformation(); // Read only the header information
    return (imageIO->GetNumberOfDimensions() == 4 && imageIO->GetDimensions(3) > 1);
  }
  catch (itk::ExceptionObject&)
  {
    return false;
  }
}

//----------------------------------------------------------------------------
// This function reads a data from a file.  The data extent/axes
// are assumed to be the same as the file extent/order.
void vtkITKImageSequenceReader::ExecuteDataWithInformation(vtkDataObject* output, vtkInformation* outInfo)
{
  this->HeaderKeyValueMap.clear();
  this->AxisLabels.clear();
  this->AxisUnits.clear();
  this->VoxelValueUnit.clear();
  this->VoxelValueLabel.clear();
  this->SequenceAxisLabel.clear();
  this->SequenceAxisUnit.clear();

  if (this->FileName == nullptr)
  {
    vtkErrorMacro("A file name must be specified.");
    this->SetErrorCode(vtkErrorCode::NoFileNameError);
    return;
  }

  vtkImageData* data = vtkImageData::SafeDownCast(output);
  data->SetExtent(0, -1, 0, -1, 0, -1);
  data->AllocateScalars(outInfo);
  data->SetExtent(outInfo->Get(vtkStreamingDemandDrivenPipeline::WHOLE_EXTENT()));

  bool measurementFrameMatrixExplicitlySpecified = false;

  try
  {
    // Read header to decide dimensions, pixel type, and scalar type
    itk::ImageIOBase::Pointer imageIO;
    int listDim{ -1 };
    itk::NrrdImageIO::Pointer nrrdImageIO = itk::NrrdImageIO::New();
    if (nrrdImageIO->CanReadFile(this->GetFileName()))
    {
      imageIO = nrrdImageIO;
      listDim = this->Internal->ReadNrrdImageInformation(nrrdImageIO);
    }
    else
    {
      // Only NRRD and NIfTI file formats are supported
      itk::NiftiImageIO::Pointer niftiImageIO = itk::NiftiImageIO::New();
      if (!niftiImageIO->CanReadFile(this->GetFileName()))
      {
        if (vtkITKArchetypeImageSeriesReader::IsNifti2File(this->GetFileName()))
        {
          vtkErrorMacro("Cannot read file '" << this->GetFileName()
                                             << "': NIfTI-2 file format is not supported. Convert the file to NIfTI-1 or NRRD format using another application.");
        }
        else
        {
          vtkErrorMacro("Cannot read the image file: " << this->GetFileName() << ". Only NRRD and NIfTI file formats are supported.");
        }
        this->SetErrorCode(vtkErrorCode::CannotOpenFileError);
        return;
      }
      imageIO = niftiImageIO;
      listDim = this->Internal->ReadNiftiImageInformation(niftiImageIO);
    }
    if (listDim < 0)
    {
      // Error has been already logged
      return;
    }
    itk::MetaDataDictionary thisDic = imageIO->GetMetaDataDictionary();

    if (this->Debug)
    {
      // Print relevant image metadata (kept for debugging when adding support for new data types)
      unsigned int dimension = imageIO->GetNumberOfDimensions();
      std::cerr << "Dimensions: " << dimension << std::endl;
      for (unsigned int i = 0; i < dimension; ++i)
      {
        std::cerr << "Size of dimension " << i << ": " << imageIO->GetDimensions(i) << std::endl;
      }
      std::cerr << "Pixel Type: " << imageIO->GetPixelTypeAsString(imageIO->GetPixelType()) << std::endl;
      std::cerr << "Component Type: " << imageIO->GetComponentTypeAsString(imageIO->GetComponentType()) << std::endl;
    }

    // Measurement frame
    vtkNew<vtkMatrix4x4> measurementFrameMatrix;
    if (vtkITKArchetypeImageSeriesReader::ReadMeasurementFrameMatrixFromMetaDataDictionary(thisDic, measurementFrameMatrix))
    {
      measurementFrameMatrixExplicitlySpecified = true;
    }
    else if (imageIO.GetPointer() != nrrdImageIO.GetPointer())
    {
      // ITK converts NIfTI displacement vectors (intent code 1006) from RAS to LPS when reading,
      // therefore they are spatial vectors in LPS coordinate system (same as if LPS measurement frame was specified).
      std::string intentCode;
      if (itk::ExposeMetaData<std::string>(thisDic, "intent_code", intentCode) && intentCode == "1006")
      {
        measurementFrameMatrixExplicitlySpecified = true;
      }
    }

    bool isPixelAxisListKind = vtkITKArchetypeImageSeriesReader::IsListPixelComponentTypeInMetaDataDictionary(thisDic);

    // Check if the image can be loaded
    const unsigned int numberOfDimensions = imageIO->GetNumberOfDimensions();
    if (numberOfDimensions != 3 && numberOfDimensions != 4)
    {
      // 3 dimensions: 2D+t sequence, frames are loaded as single-slice 3D volumes
      // 4 dimensions: 3D+t sequence
      vtkErrorMacro("Unexpected number of dimensions: " << numberOfDimensions);
      this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
      return;
    }
    switch (imageIO->GetPixelType())
    {
      case itk::CommonEnums::IOPixel::SCALAR: break;
      case itk::CommonEnums::IOPixel::RGB:
        this->SetVoxelVectorType(vtkITKImageWriter::VoxelVectorTypeColorRGB);
        if (imageIO->GetComponentType() != itk::ImageIOBase::IOComponentEnum::UCHAR)
        {
          vtkErrorMacro("Unexpected component type for RGB voxel: " << imageIO->GetComponentTypeAsString(imageIO->GetComponentType()));
          this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
          return;
        }
        break;
      case itk::CommonEnums::IOPixel::RGBA:
        this->SetVoxelVectorType(vtkITKImageWriter::VoxelVectorTypeColorRGBA);
        if (imageIO->GetComponentType() != itk::ImageIOBase::IOComponentEnum::UCHAR)
        {
          vtkErrorMacro("Unexpected component type for RGBA voxel: " << imageIO->GetComponentTypeAsString(imageIO->GetComponentType()));
          this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
          return;
        }
        break;
      case itk::CommonEnums::IOPixel::VECTOR:
        if (measurementFrameMatrixExplicitlySpecified && (numberOfDimensions == 4 || !isPixelAxisListKind))
        {
          this->VoxelVectorType = vtkITKImageWriter::VoxelVectorTypeSpatial;
        }
        else
        {
          // If measurement frame was not explicitly specified, then we cannot be sure the vector is spatial
          this->VoxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
        }
        if (numberOfDimensions == 4 && (imageIO->GetNumberOfComponents() < 2 || imageIO->GetNumberOfComponents() > 4))
        {
          vtkErrorMacro("Unexpected number of components for vector voxel: " << imageIO->GetNumberOfComponents());
          this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
          return;
        }
        break;
      case itk::CommonEnums::IOPixel::COVARIANTVECTOR:
        if (numberOfDimensions == 4)
        {
          this->SetVoxelVectorType(vtkITKImageWriter::VoxelVectorTypeSpatialCovariant);
          break;
        }
        [[fallthrough]];
      default:
        vtkErrorMacro("Unexpected pixel type: " << imageIO->GetPixelType());
        this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
        return;
    }
    if (vtkITKImageIOUtilities::GetVTKScalarType(imageIO->GetComponentType()) == VTK_VOID)
    {
      vtkErrorMacro("Unexpected component type: " << imageIO->GetComponentTypeAsString(imageIO->GetComponentType()));
      this->SetErrorCode(vtkErrorCode::UnrecognizedFileTypeError);
      return;
    }

    // Load image from file
    vtkITKExecuteDataFromFile(this, this->CachedImages, listDim, imageIO, this->VoxelVectorType);
  }
  catch (itk::InvalidArgumentError& e)
  {
    vtkDebugMacro(<< "Could not read file as sequence" << e);
    this->SetErrorCode(vtkErrorCode::FileFormatError);
    // return successful read, because this is an expected error when the user
    // has selected a file that doesn't happen to be a sequence.  So it's a file
    // format error, but not something that should trigger a VTK pipeline error
    // (at least not as used in vtkMRMLStorageNodes).
    return;
  }
  catch (itk::ExceptionObject& e)
  {
    vtkErrorMacro(<< "Exception from vtkITK when reading image sequence: " << e << "\n");
    this->SetErrorCode(vtkErrorCode::FileFormatError);
    return;
  }

  vtkImageData* loadedImage = this->GetCachedImage(this->GetCurrentFrameIndex());
  if (loadedImage && data)
  {
    data->DeepCopy(loadedImage);
  }
}

//----------------------------------------------------------------------------
unsigned int vtkITKImageSequenceReader::GetNumberOfCachedImages()
{
  return this->CachedImages.size();
}

//----------------------------------------------------------------------------
vtkImageData* vtkITKImageSequenceReader::GetCachedImage(unsigned int index)
{
  if (index >= this->CachedImages.size())
  {
    return nullptr;
  }
  return this->CachedImages[index];
}

//----------------------------------------------------------------------------
void vtkITKImageSequenceReader::ClearCachedImages()
{
  this->CachedImages.clear();
}
