/*=========================================================================

  Copyright Brigham and Women's Hospital (BWH) All Rights Reserved.

  See COPYRIGHT.txt
  or http://www.slicer.org/copyright/copyright.txt for details.

==========================================================================*/

#ifndef vtkITKImageIOUtilities_h
#define vtkITKImageIOUtilities_h

// Helper functions for reading and writing images with ITK image IO classes directly.
// Using the image IO directly (instead of itk::ImageFileReader/Writer) avoids compiling
// a separate ITK pipeline for each pixel type, which makes the library much smaller.

// VTK includes
#include <vtkType.h>

// ITK includes
#include <itkImageIOBase.h>
#include <itkImageIOFactory.h>
#include <itkObjectFactoryBase.h>

// STD includes
#include <sstream>

namespace vtkITKImageIOUtilities
{

/// Get the ITK component type that corresponds to a VTK scalar type.
/// Returns UNKNOWNCOMPONENTTYPE if there is no corresponding ITK component type.
inline itk::IOComponentEnum GetITKComponentType(int vtkScalarType)
{
  switch (vtkScalarType)
  {
    case VTK_CHAR: return itk::ImageIOBase::MapPixelType<char>::CType;
    case VTK_SIGNED_CHAR: return itk::ImageIOBase::MapPixelType<signed char>::CType;
    case VTK_UNSIGNED_CHAR: return itk::ImageIOBase::MapPixelType<unsigned char>::CType;
    case VTK_SHORT: return itk::ImageIOBase::MapPixelType<short>::CType;
    case VTK_UNSIGNED_SHORT: return itk::ImageIOBase::MapPixelType<unsigned short>::CType;
    case VTK_INT: return itk::ImageIOBase::MapPixelType<int>::CType;
    case VTK_UNSIGNED_INT: return itk::ImageIOBase::MapPixelType<unsigned int>::CType;
    case VTK_LONG: return itk::ImageIOBase::MapPixelType<long>::CType;
    case VTK_UNSIGNED_LONG: return itk::ImageIOBase::MapPixelType<unsigned long>::CType;
    case VTK_LONG_LONG: return itk::ImageIOBase::MapPixelType<long long>::CType;
    case VTK_UNSIGNED_LONG_LONG: return itk::ImageIOBase::MapPixelType<unsigned long long>::CType;
    case VTK_FLOAT: return itk::ImageIOBase::MapPixelType<float>::CType;
    case VTK_DOUBLE: return itk::ImageIOBase::MapPixelType<double>::CType;
    default: return itk::IOComponentEnum::UNKNOWNCOMPONENTTYPE;
  }
}

/// Get the VTK scalar type that corresponds to an ITK component type.
/// Returns VTK_VOID if there is no corresponding VTK scalar type.
inline int GetVTKScalarType(itk::IOComponentEnum componentType)
{
  switch (componentType)
  {
    case itk::IOComponentEnum::CHAR: return VTK_CHAR;
    case itk::IOComponentEnum::UCHAR: return VTK_UNSIGNED_CHAR;
    case itk::IOComponentEnum::SHORT: return VTK_SHORT;
    case itk::IOComponentEnum::USHORT: return VTK_UNSIGNED_SHORT;
    case itk::IOComponentEnum::INT: return VTK_INT;
    case itk::IOComponentEnum::UINT: return VTK_UNSIGNED_INT;
    case itk::IOComponentEnum::LONG: return VTK_LONG;
    case itk::IOComponentEnum::ULONG: return VTK_UNSIGNED_LONG;
    case itk::IOComponentEnum::LONGLONG: return VTK_LONG_LONG;
    case itk::IOComponentEnum::ULONGLONG: return VTK_UNSIGNED_LONG_LONG;
    case itk::IOComponentEnum::FLOAT: return VTK_FLOAT;
    case itk::IOComponentEnum::DOUBLE: return VTK_DOUBLE;
    default: return VTK_VOID;
  }
}

/// Create an image IO for writing a file.
/// If imageIOClassName is specified and an image IO with that name exists, then that is used,
/// otherwise the image IO is chosen based on the file name.
/// Throws an exception if no image IO is found (same as itk::ImageFileWriter).
inline itk::ImageIOBase::Pointer CreateImageIOForWriting(const char* fileName, const char* imageIOClassName)
{
  itk::ImageIOBase::Pointer imageIO;
  if (imageIOClassName)
  {
    itk::LightObject::Pointer object = itk::ObjectFactoryBase::CreateInstance(imageIOClassName);
    imageIO = dynamic_cast<itk::ImageIOBase*>(object.GetPointer());
  }
  if (imageIO.IsNull())
  {
    imageIO = itk::ImageIOFactory::CreateImageIO(fileName, itk::ImageIOFactory::IOFileModeEnum::WriteMode);
  }
  if (imageIO.IsNull())
  {
    std::ostringstream msg;
    msg << "Could not create IO object for writing file " << fileName;
    throw itk::ExceptionObject(__FILE__, __LINE__, msg.str(), ITK_LOCATION);
  }
  return imageIO;
}

/// Set the region to read or write to the full image.
/// Dimensions must be already set in the image IO.
inline void SetFullIORegion(itk::ImageIOBase* imageIO)
{
  const unsigned int numberOfDimensions = imageIO->GetNumberOfDimensions();
  itk::ImageIORegion region(numberOfDimensions);
  for (unsigned int i = 0; i < numberOfDimensions; ++i)
  {
    region.SetIndex(i, 0);
    region.SetSize(i, imageIO->GetDimensions(i));
  }
  imageIO->SetIORegion(region);
}

} // namespace vtkITKImageIOUtilities

#endif
