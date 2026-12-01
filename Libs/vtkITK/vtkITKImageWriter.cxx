/*=========================================================================

  Copyright Brigham and Women's Hospital (BWH) All Rights Reserved.

  See COPYRIGHT.txt
  or http://www.slicer.org/copyright/copyright.txt for details.

  Program:   vtkITK
  Module:    $HeadURL$
  Date:      $Date$
  Version:   $Revision$

==========================================================================*/

// vtkITK includes
#include "vtkITKImageIOUtilities.h"
#include "vtkITKImageWriter.h"

// VTK includes
#include <vtkErrorCode.h>
#include <vtkFloatArray.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkSmartPointer.h>
#include <vtkStreamingDemandDrivenPipeline.h>
#include <vtkVersion.h>

// STD includes
#include <cstring>
#include <iostream>

// VTKsys includes
#include <vtksys/SystemTools.hxx>

// ITK includes
#include <itkMetaDataDictionary.h>
#include <itkMetaDataObject.h>
#include <itkMetaDataObjectBase.h>

vtkStandardNewMacro(vtkITKImageWriter);

namespace
{
//----------------------------------------------------------------------------
/// Write the image using ITK image IO.
/// If dimension is 2 then only the first slice of the image is written.
void ITKWriteVTKImage(vtkITKImageWriter* self,
                      vtkImageData* inputImage,
                      char* fileName,
                      vtkMatrix4x4* rasToIjkMatrix,
                      unsigned int dimension,
                      itk::IOPixelEnum pixelType,
                      vtkMatrix4x4* measurementFrameMatrix = nullptr,
                      int voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined)
{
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

  double direction[3][3] = { { 1.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 }, { 0.0, 0.0, 1.0 } };
  double origin[3] = { 0.0, 0.0, 0.0 };

  double mag[3] = { 0.0 };
  for (int i = 0; i < 3; i++)
  {
    // normalize vectors
    mag[i] = 0;
    for (int j = 0; j < 3; j++)
    {
      mag[i] += ijkToRasMatrix->GetElement(i, j) * ijkToRasMatrix->GetElement(i, j);
    }
    if (mag[i] == 0.0)
    {
      mag[i] = 1;
    }
    mag[i] = sqrt(mag[i]);
  }

  for (int i = 0; i < 3; i++)
  {
    for (int j = 0; j < 3; j++)
    {
      ijkToRasMatrix->SetElement(i, j, ijkToRasMatrix->GetElement(i, j) / mag[i]);
    }
  }

  // ITK image direction are in LPS space
  // convert from ijkToRas to ijkToLps
  vtkNew<vtkMatrix4x4> rasToLpsMatrix;
  rasToLpsMatrix->Identity();
  rasToLpsMatrix->SetElement(0, 0, -1);
  rasToLpsMatrix->SetElement(1, 1, -1);

  vtkNew<vtkMatrix4x4> ijkToLpsMatrix;
  vtkMatrix4x4::Multiply4x4(ijkToRasMatrix, rasToLpsMatrix, ijkToLpsMatrix);

  for (unsigned int i = 0; i < dimension; i++)
  {
    origin[i] = ijkToRasMatrix->GetElement(3, i);
    for (unsigned int j = 0; j < dimension; j++)
    {
      if (dimension == 2)
      {
        direction[j][i] = (i == j) ? 1. : 0;
      }
      else
      {
        direction[j][i] = ijkToLpsMatrix->GetElement(i, j);
      }
    }
  }

  origin[0] *= -1;
  origin[1] *= -1;

  // The file stores the position of the first voxel of the image extent
  int* extent = inputImage->GetExtent();
  double firstVoxelPosition[3] = { origin[0], origin[1], origin[2] };
  for (unsigned int i = 0; i < dimension; i++)
  {
    for (unsigned int j = 0; j < dimension; j++)
    {
      firstVoxelPosition[i] += direction[i][j] * mag[j] * extent[2 * j];
    }
  }

  // Temporarily switch image voxel values from RAS to LPS
  bool convertVectorVoxelsToLPS = (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial //
                                   || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant);
  bool convertedVectorVoxelsToLPS = false;

  try
  {
    itk::ImageIOBase::Pointer imageIO = vtkITKImageIOUtilities::CreateImageIOForWriting(fileName, self->GetImageIOClassName());
    imageIO->SetNumberOfDimensions(dimension);
    for (unsigned int i = 0; i < dimension; i++)
    {
      imageIO->SetDimensions(i, extent[2 * i + 1] - extent[2 * i] + 1);
      imageIO->SetSpacing(i, mag[i]);
      imageIO->SetOrigin(i, firstVoxelPosition[i]);
      std::vector<double> axisDirection(dimension);
      for (unsigned int j = 0; j < dimension; j++)
      {
        axisDirection[j] = direction[j][i];
      }
      imageIO->SetDirection(i, axisDirection);
    }
    imageIO->SetPixelType(pixelType);
    imageIO->SetComponentType(vtkITKImageIOUtilities::GetITKComponentType(inputImage->GetScalarType()));
    imageIO->SetNumberOfComponents(inputImage->GetNumberOfScalarComponents());
    imageIO->SetUseCompression(self->GetUseCompression() != 0);

    itk::MetaDataDictionary dictionary;
    if (measurementFrameMatrix != nullptr)
    {
      vtkITKImageWriter::WriteMeasurementFrameMatrixToMetaDataDictionary(dictionary, measurementFrameMatrix);
    }
    if (self->GetVoxelValueUnit() && strlen(self->GetVoxelValueUnit()) > 0 && inputImage->GetNumberOfScalarComponents() > 1)
    {
      // Unit of the voxel values is stored in the "units" field of the pixel (component) axis of NRRD files
      itk::EncapsulateMetaData<std::string>(dictionary, "NRRD_units[pixel]", std::string(self->GetVoxelValueUnit()));
    }
    if (self->GetVoxelValueLabel() && strlen(self->GetVoxelValueLabel()) > 0 && inputImage->GetNumberOfScalarComponents() > 1)
    {
      // Quantity of the voxel values is stored in the "labels" field of the pixel (component) axis of NRRD files
      itk::EncapsulateMetaData<std::string>(dictionary, "NRRD_labels[pixel]", std::string(self->GetVoxelValueLabel()));
    }
    imageIO->SetMetaDataDictionary(dictionary);

    vtkITKImageIOUtilities::SetFullIORegion(imageIO);
    imageIO->SetFileName(fileName);

    if (convertVectorVoxelsToLPS)
    {
      vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(inputImage);
      convertedVectorVoxelsToLPS = true;
    }
    imageIO->Write(inputImage->GetScalarPointer());
  }
  catch (itk::ExceptionObject& exception)
  {
    // Convert vector voxel values back to RAS if they were converted to LPS
    if (convertedVectorVoxelsToLPS)
    {
      vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(inputImage);
    }
    exception.Print(std::cerr);
    throw;
  }

  // Convert vector voxel values back to RAS if they were converted to LPS
  if (convertedVectorVoxelsToLPS)
  {
    vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(inputImage);
  }
}
} // namespace

//----------------------------------------------------------------------------
vtkITKImageWriter::vtkITKImageWriter()
{
  this->FileName = nullptr;
  this->RasToIJKMatrix = nullptr;
  this->MeasurementFrameMatrix = nullptr;
  this->UseCompression = 0;
  this->ImageIOClassName = nullptr;
  this->VoxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
  this->VoxelValueUnit = nullptr;
  this->VoxelValueLabel = nullptr;
}

//----------------------------------------------------------------------------
vtkITKImageWriter::~vtkITKImageWriter()
{
  // get rid of memory allocated for file names
  if (this->FileName)
  {
    delete[] this->FileName;
    this->FileName = nullptr;
  }

  this->SetVoxelValueUnit(nullptr);
  this->SetVoxelValueLabel(nullptr);

  if (this->ImageIOClassName)
  {
    delete[] this->ImageIOClassName;
    this->ImageIOClassName = nullptr;
  }
}

//----------------------------------------------------------------------------
void vtkITKImageWriter::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);

  os << indent << "FileName: " << (this->FileName ? this->FileName : "(none)") << "\n";
  os << indent << "ImageIOClassName: " << (this->ImageIOClassName ? this->ImageIOClassName : "(none)") << "\n";
}

//----------------------------------------------------------------------------
// This function sets the name of the file.
void vtkITKImageWriter::SetFileName(const char* name)
{
  if (this->FileName && name && (!strcmp(this->FileName, name)))
  {
    return;
  }
  if (!name && !this->FileName)
  {
    return;
  }
  if (this->FileName)
  {
    delete[] this->FileName;
  }

  this->FileName = new char[strlen(name) + 1];
  strcpy(this->FileName, name);
  this->Modified();
}

//----------------------------------------------------------------------------
// Writes all the data from the input.
void vtkITKImageWriter::Write()
{
  vtkImageData* inputImage = this->GetImageDataInput(0);
  vtkPointData* pointData = nullptr;
  if (inputImage)
  {
    pointData = inputImage->GetPointData();
  }
  if (pointData == nullptr)
  {
    vtkErrorMacro(<< "vtkITKImageWriter: No image to write");
    return;
  }
  if (!this->FileName)
  {
    vtkErrorMacro(<< "vtkITKImageWriter: Please specify a FileName");
    return;
  }

  this->SetErrorCode(vtkErrorCode::NoError);
  this->UpdateInformation();
  if (this->GetOutputInformation(0))
  {
    this->GetOutputInformation(0)->Set(vtkStreamingDemandDrivenPipeline::UPDATE_EXTENT(), this->GetOutputInformation(0)->Get(vtkStreamingDemandDrivenPipeline::WHOLE_EXTENT()), 6);
  }
  int inputDataType = pointData->GetScalars()   ? pointData->GetScalars()->GetDataType()
                      : pointData->GetTensors() ? pointData->GetTensors()->GetDataType()
                      : pointData->GetVectors() ? pointData->GetVectors()->GetDataType()
                      : pointData->GetNormals() ? pointData->GetNormals()->GetDataType()
                                                : 0;
  int inputNumberOfScalarComponents = pointData->GetScalars()   ? pointData->GetScalars()->GetNumberOfComponents()
                                      : pointData->GetTensors() ? pointData->GetTensors()->GetNumberOfComponents()
                                      : pointData->GetVectors() ? pointData->GetVectors()->GetNumberOfComponents()
                                      : pointData->GetNormals() ? pointData->GetNormals()->GetNumberOfComponents()
                                                                : 0;
  int voxelVectorType = this->GetVoxelVectorType();
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
  {
    if (inputNumberOfScalarComponents != 3)
    {
      vtkWarningMacro(<< "vtkITKImageWriter: VoxelVectorType is set to Spatial or SpatialCovariant, but the input image does not have 3 scalar components.");
      voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
    }
  }
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeUndefined)
  {
    // Try to guess voxel type
    if (inputDataType == VTK_UNSIGNED_CHAR || inputDataType == VTK_CHAR)
    {
      if (inputNumberOfScalarComponents == 3)
      {
        voxelVectorType = vtkITKImageWriter::VoxelVectorTypeColorRGB;
      }
      else if (inputNumberOfScalarComponents == 4)
      {
        voxelVectorType = vtkITKImageWriter::VoxelVectorTypeColorRGBA;
      }
    }
  }
  if ((voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGB || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGBA) //
      && inputDataType != VTK_UNSIGNED_CHAR                                                                                             //
      && vtkITKImageWriter::IsNiftiFile(this->FileName, this->ImageIOClassName))
  {
    // NIfTI file format can only store color images with unsigned char components (RGB24 and RGBA32 data types)
    vtkWarningMacro(<< "NIfTI file format can only store color images with unsigned char components."
                    << " The image is saved as a vector image, the color voxel type is not saved.");
    voxelVectorType = vtkITKImageWriter::VoxelVectorTypeUndefined;
  }
  vtkSmartPointer<vtkMatrix4x4> measurementFrameMatrix = this->MeasurementFrameMatrix;
  if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatial || voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
  {
    if (!measurementFrameMatrix)
    {
      // Set measurement frame matrix to indicate that the vector is spatial.
      measurementFrameMatrix = vtkSmartPointer<vtkMatrix4x4>::New();
    }
  }

  // Get ITK pixel type
  vtkSmartPointer<vtkImageData> imageToWrite = inputImage;
  itk::IOPixelEnum pixelType = itk::IOPixelEnum::SCALAR;
  // Measurement frame and voxel vector type are only written for 3-component vectors and tensors
  bool writeVectorInformation = false;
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
      // RGB color image
      pixelType = itk::IOPixelEnum::RGB;
    }
    else if (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeSpatialCovariant)
    {
      // Covariant spatial vector (gradient image, etc.)
      pixelType = itk::IOPixelEnum::COVARIANTVECTOR;
      writeVectorInformation = true;
    }
    else
    {
      // Displacement field or other 3-component contravariant vector image (such as velocity vector field)
      pixelType = itk::IOPixelEnum::VECTOR;
      writeVectorInformation = true;
    }
  }
  else if (inputNumberOfScalarComponents == 4)
  {
    pixelType = (voxelVectorType == vtkITKImageWriter::VoxelVectorTypeColorRGBA) ? itk::IOPixelEnum::RGBA : itk::IOPixelEnum::VECTOR;
  }
  else if (inputNumberOfScalarComponents == 9 && vtkFloatArray::SafeDownCast(pointData->GetTensors()) && pointData->GetTensors()->GetNumberOfComponents() == 9)
  {
    // Diffusion tensor image (9-component images that store voxels in the scalars array are not tensor images)
    if (inputDataType != VTK_FLOAT)
    {
      vtkErrorMacro(<< "Execute: Unknown output ScalarType");
      this->SetErrorCode(vtkErrorCode::FileFormatError);
      return;
    }
    pixelType = itk::IOPixelEnum::DIFFUSIONTENSOR3D;
    writeVectorInformation = true;
    imageToWrite = vtkSmartPointer<vtkImageData>::New();
    imageToWrite->SetDimensions(inputImage->GetDimensions());
    imageToWrite->SetOrigin(0, 0, 0);
    imageToWrite->SetSpacing(1, 1, 1);
    imageToWrite->AllocateScalars(VTK_FLOAT, 6);
    vtkFloatArray* out = vtkFloatArray::SafeDownCast(imageToWrite->GetPointData()->GetScalars());
    vtkFloatArray* in = vtkFloatArray::SafeDownCast(inputImage->GetPointData()->GetTensors());
    float inValue[9];
    float outValue[6];
    for (int i = 0; i < out->GetNumberOfTuples(); i++)
    {
      in->GetTypedTuple(i, inValue);
      // ITK expect tensors saved in upper-triangular format
      outValue[0] = inValue[0];
      outValue[1] = inValue[1];
      outValue[2] = inValue[2];
      outValue[3] = inValue[4];
      outValue[4] = inValue[7];
      outValue[5] = inValue[8];
      out->SetTuple(i, outValue);
    }
  }
  else
  {
    vtkErrorMacro(<< "Can only export images with 1, 2, 3, or 4 components or float diffusion tensor images, current image has " << inputNumberOfScalarComponents << " components");
    this->SetErrorCode(vtkErrorCode::FileFormatError);
    return;
  }

  if (vtkITKImageIOUtilities::GetITKComponentType(imageToWrite->GetScalarType()) == itk::IOComponentEnum::UNKNOWNCOMPONENTTYPE)
  {
    vtkErrorMacro(<< "Execute: Unknown output ScalarType");
    this->SetErrorCode(vtkErrorCode::FileFormatError);
    return;
  }
  if (!imageToWrite->GetScalarPointer())
  {
    vtkErrorMacro(<< "vtkITKImageWriter: Image has no scalars");
    this->SetErrorCode(vtkErrorCode::FileFormatError);
    return;
  }

  std::string fileExtension = vtksys::SystemTools::LowerCase(vtksys::SystemTools::GetFilenameLastExtension(this->GetFileName()));
  bool saveAsJPEG = (fileExtension == ".jpg") || (fileExtension == ".jpeg");
  if (saveAsJPEG)
  {
    ITKWriteVTKImage(this, imageToWrite, this->GetFileName(), this->RasToIJKMatrix, 2, pixelType);
  }
  else if (writeVectorInformation)
  {
    ITKWriteVTKImage(this, imageToWrite, this->GetFileName(), this->RasToIJKMatrix, 3, pixelType, measurementFrameMatrix, voxelVectorType);
  }
  else
  {
    ITKWriteVTKImage(this, imageToWrite, this->GetFileName(), this->RasToIJKMatrix, 3, pixelType);
  }

  if (pixelType == itk::IOPixelEnum::DIFFUSIONTENSOR3D)
  {
    inputImage->GetPointData()->SetScalars(nullptr);
  }
}

//----------------------------------------------------------------------------
void vtkITKImageWriter::ConvertSpatialVectorVoxelsBetweenRasLps(vtkImageData* imageData)
{
  vtkIdType numberOfTuples = imageData->GetPointData()->GetScalars()->GetNumberOfTuples();
  if (imageData->GetScalarType() == VTK_DOUBLE)
  {
    double* displacementVectors = reinterpret_cast<double*>(imageData->GetScalarPointer());
    for (vtkIdType tuple = 0; tuple < numberOfTuples; tuple++)
    {
      *displacementVectors = -(*displacementVectors);
      displacementVectors++;
      *displacementVectors = -(*displacementVectors);
      displacementVectors++;
      displacementVectors++;
    }
    imageData->GetPointData()->GetScalars()->Modified();
  }
  else if (imageData->GetScalarType() == VTK_FLOAT)
  {
    float* displacementVectors = reinterpret_cast<float*>(imageData->GetScalarPointer());
    for (vtkIdType tuple = 0; tuple < numberOfTuples; tuple++)
    {
      *displacementVectors = -(*displacementVectors);
      displacementVectors++;
      *displacementVectors = -(*displacementVectors);
      displacementVectors++;
      displacementVectors++;
    }
    imageData->GetPointData()->GetScalars()->Modified();
  }
  else
  {
    vtkGenericWarningMacro("Displacements are expected to be stored as double or float. Vector values will not be converted from LPS to RAS.");
  }
}

//----------------------------------------------------------------------------
bool vtkITKImageWriter::IsNiftiFile(const char* fileName, const char* imageIOClassName)
{
  if (imageIOClassName)
  {
    return strcmp(imageIOClassName, "NiftiImageIO") == 0;
  }
  if (!fileName)
  {
    return false;
  }
  // ITK image IO is selected based on file extension
  const std::string lowerCaseFileName = vtksys::SystemTools::LowerCase(fileName);
  for (const char* extension : { ".nii", ".nii.gz", ".nia", ".hdr", ".img", ".img.gz" })
  {
    if (vtksys::SystemTools::StringEndsWith(lowerCaseFileName, extension))
    {
      return true;
    }
  }
  return false;
}

//----------------------------------------------------------------------------
void vtkITKImageWriter::WriteMeasurementFrameMatrixToMetaDataDictionary(itk::MetaDataDictionary& dictionary, vtkMatrix4x4* measurementFrameMatrix)
{
  typedef std::vector<std::vector<double>> DoubleVectorType;

  DoubleVectorType tagvalue;
  tagvalue.resize(3);
  for (int i = 0; i < 3; i++)
  {
    tagvalue[i].resize(3);
    for (int j = 0; j < 3; j++)
    {
      tagvalue[i][j] = measurementFrameMatrix->GetElement(i, j);
    }
  }

  itk::EncapsulateMetaData<DoubleVectorType>(dictionary, "NRRD_measurement frame", tagvalue);
}
