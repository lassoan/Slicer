import os
import tempfile
import unittest

import numpy as np
import vtk
import vtkITK
import vtkTeem
from vtk.util import numpy_support

"""
Tests writing and reading images and image sequences with all supported scalar and pixel types.

To run from the Slicer Python console:

exec(open('/path/to/Slicer/Libs/vtkITK/Testing/vtkITKImageIOTest.py').read()); unittest.main(argv=["", "-v"], exit=False)
"""

SCALAR_TYPES = [
    vtk.VTK_CHAR,
    vtk.VTK_SIGNED_CHAR,
    vtk.VTK_UNSIGNED_CHAR,
    vtk.VTK_SHORT,
    vtk.VTK_UNSIGNED_SHORT,
    vtk.VTK_INT,
    vtk.VTK_UNSIGNED_INT,
    vtk.VTK_LONG_LONG,
    vtk.VTK_UNSIGNED_LONG_LONG,
    vtk.VTK_FLOAT,
    vtk.VTK_DOUBLE,
]


def readScalarType(scalarType):
    """Signed char is stored in files as char, so it is read as char."""
    return vtk.VTK_CHAR if scalarType == vtk.VTK_SIGNED_CHAR else scalarType


def createImage(scalarType, numberOfComponents, dimensions=(5, 4, 3), seed=0, extentStart=(0, 0, 0)):
    image = vtk.vtkImageData()
    image.SetExtent(
        extentStart[0], extentStart[0] + dimensions[0] - 1,
        extentStart[1], extentStart[1] + dimensions[1] - 1,
        extentStart[2], extentStart[2] + dimensions[2] - 1)
    image.AllocateScalars(scalarType, numberOfComponents)
    array = numpy_support.vtk_to_numpy(image.GetPointData().GetScalars())
    array[:] = np.random.default_rng(seed).integers(0, 100, array.shape).astype(array.dtype)
    return image


def createIjkToRasMatrix():
    transform = vtk.vtkTransform()
    transform.Translate(10.0, -20.0, 5.0)
    transform.RotateX(20)
    transform.RotateZ(-35)
    transform.Scale(1.5, 0.7, 2.0)
    ijkToRas = vtk.vtkMatrix4x4()
    ijkToRas.DeepCopy(transform.GetMatrix())
    return ijkToRas


def invert(matrix):
    inverted = vtk.vtkMatrix4x4()
    vtk.vtkMatrix4x4.Invert(matrix, inverted)
    return inverted


def matrixToArray(matrix):
    return np.array([[matrix.GetElement(i, j) for j in range(4)] for i in range(4)])


def scalarsToArray(image):
    return numpy_support.vtk_to_numpy(image.GetPointData().GetScalars())


class vtkITKImageIOTest(unittest.TestCase):
    def setUp(self):
        self.tempDir = tempfile.TemporaryDirectory()
        self.ijkToRas = createIjkToRasMatrix()

    def tearDown(self):
        self.tempDir.cleanup()

    def writeImage(self, image, fileName, voxelVectorType=vtkITK.vtkITKImageWriter.VoxelVectorTypeUndefined):
        filePath = os.path.join(self.tempDir.name, fileName)
        writer = vtkITK.vtkITKImageWriter()
        writer.SetInputData(image)
        writer.SetFileName(filePath)
        rasToIjk = invert(self.ijkToRas)  # the writer does not keep a reference to the matrix
        writer.SetRasToIJKMatrix(rasToIjk)
        writer.SetVoxelVectorType(voxelVectorType)
        writer.Write()
        return filePath

    def writeSequence(self, images, fileName, voxelVectorType=vtkITK.vtkITKImageWriter.VoxelVectorTypeUndefined):
        filePath = os.path.join(self.tempDir.name, fileName)
        writer = vtkITK.vtkITKImageSequenceWriter()
        for image in images:
            writer.AddInputDataObject(0, image)
        writer.SetFileName(filePath)
        rasToIjk = invert(self.ijkToRas)  # the writer does not keep a reference to the matrix
        writer.SetRasToIJKMatrix(rasToIjk)
        writer.SetVoxelVectorType(voxelVectorType)
        writer.Write()
        return filePath

    def readSequence(self, filePath):
        reader = vtkITK.vtkITKImageSequenceReader()
        reader.SetFileName(filePath)
        reader.Update()
        self.assertEqual(reader.GetErrorCode(), 0)
        return reader

    def test_image_writer_types(self):
        """Write images of all scalar types and number of components and compare to what the NRRD reader of vtkTeem reads."""
        for scalarType in SCALAR_TYPES:
            if scalarType in (vtk.VTK_LONG_LONG, vtk.VTK_UNSIGNED_LONG_LONG):
                # vtkTeemNRRDReader cannot read 64-bit integer types
                continue
            for numberOfComponents in (1, 2, 3, 4):
                with self.subTest(scalarType=scalarType, numberOfComponents=numberOfComponents):
                    image = createImage(scalarType, numberOfComponents)
                    filePath = self.writeImage(image, "image.nrrd")
                    reader = vtkTeem.vtkTeemNRRDReader()
                    reader.SetFileName(filePath)
                    reader.Update()
                    readArray = reader.GetOutput().GetPointData().GetArray(0)
                    self.assertEqual(readArray.GetDataType(), readScalarType(scalarType))
                    self.assertEqual(readArray.GetNumberOfComponents(), numberOfComponents)
                    np.testing.assert_array_equal(numpy_support.vtk_to_numpy(readArray), scalarsToArray(image))
                    np.testing.assert_allclose(matrixToArray(reader.GetRasToIjkMatrix()), matrixToArray(invert(self.ijkToRas)), atol=1e-6)

    def test_image_writer_extent_start(self):
        """Position of the first voxel of the extent is written as origin."""
        image = createImage(vtk.VTK_SHORT, 1, extentStart=(2, -3, 1))
        filePath = self.writeImage(image, "image.nrrd")
        reader = vtkTeem.vtkTeemNRRDReader()
        reader.SetFileName(filePath)
        reader.Update()
        expectedOrigin = self.ijkToRas.MultiplyPoint((2, -3, 1, 1))[:3]
        readIjkToRas = invert(reader.GetRasToIjkMatrix())
        np.testing.assert_allclose([readIjkToRas.GetElement(i, 3) for i in range(3)], expectedOrigin, atol=1e-6)

    def test_image_writer_spatial_vectors(self):
        """Spatial vectors are written in LPS and the input image is not modified."""
        image = createImage(vtk.VTK_FLOAT, 3)
        voxelsBefore = scalarsToArray(image).copy()
        filePath = self.writeImage(image, "vectors.nrrd", vtkITK.vtkITKImageWriter.VoxelVectorTypeSpatial)
        np.testing.assert_array_equal(scalarsToArray(image), voxelsBefore)
        reader = vtkTeem.vtkTeemNRRDReader()
        reader.SetFileName(filePath)
        reader.Update()
        expectedVoxels = voxelsBefore.copy()
        expectedVoxels[:, 0:2] *= -1
        np.testing.assert_array_equal(numpy_support.vtk_to_numpy(reader.GetOutput().GetPointData().GetArray(0)), expectedVoxels)

    def test_sequence_write_read_types(self):
        """Write and read image sequences of all scalar and pixel types."""
        writerClass = vtkITK.vtkITKImageWriter
        pixelTypes = [
            (1, writerClass.VoxelVectorTypeUndefined),
            (2, writerClass.VoxelVectorTypeUndefined),
            (3, writerClass.VoxelVectorTypeUndefined),
            (3, writerClass.VoxelVectorTypeSpatial),
            (3, writerClass.VoxelVectorTypeSpatialCovariant),
            (3, writerClass.VoxelVectorTypeColorRGB),
            (4, writerClass.VoxelVectorTypeUndefined),
            (4, writerClass.VoxelVectorTypeColorRGBA),
        ]
        for scalarType in SCALAR_TYPES:
            for numberOfComponents, voxelVectorType in pixelTypes:
                isColor = voxelVectorType in (writerClass.VoxelVectorTypeColorRGB, writerClass.VoxelVectorTypeColorRGBA)
                if isColor and scalarType != vtk.VTK_UNSIGNED_CHAR:
                    # only unsigned char color images can be read
                    continue
                with self.subTest(scalarType=scalarType, numberOfComponents=numberOfComponents, voxelVectorType=voxelVectorType):
                    images = [createImage(scalarType, numberOfComponents, seed=frame) for frame in range(3)]
                    imageVoxelsBefore = [scalarsToArray(image).copy() for image in images]
                    filePath = self.writeSequence(images, "sequence.seq.nrrd", voxelVectorType)
                    # Input images are not modified
                    for image, voxelsBefore in zip(images, imageVoxelsBefore, strict=True):
                        np.testing.assert_array_equal(scalarsToArray(image), voxelsBefore)

                    reader = self.readSequence(filePath)
                    self.assertEqual(reader.GetNumberOfFrames(), 3)
                    self.assertEqual(reader.GetNumberOfCachedImages(), 3)
                    if voxelVectorType != writerClass.VoxelVectorTypeUndefined:
                        self.assertEqual(reader.GetVoxelVectorType(), voxelVectorType)
                    np.testing.assert_allclose(matrixToArray(reader.GetRasToIjkMatrix()), matrixToArray(invert(self.ijkToRas)), atol=1e-6)
                    for frame in range(3):
                        frameImage = reader.GetCachedImage(frame)
                        self.assertEqual(frameImage.GetDimensions(), (5, 4, 3))
                        self.assertEqual(frameImage.GetScalarType(), readScalarType(scalarType))
                        self.assertEqual(frameImage.GetNumberOfScalarComponents(), numberOfComponents)
                        np.testing.assert_array_equal(scalarsToArray(frameImage), scalarsToArray(images[frame]))

    def test_sequence_read_list_axis_position(self):
        """Read sequences where the list axis is not the last axis."""
        rng = np.random.default_rng(5)
        voxels = rng.integers(0, 1000, (2, 4, 3, 5)).astype(np.int32)  # size: x=5, list=3, y=4, z=2
        filePath = os.path.join(self.tempDir.name, "listmiddle.seq.nrrd")
        with open(filePath, "wb") as f:
            f.write(
                b"NRRD0004\ntype: int\ndimension: 4\nspace: left-posterior-superior\nsizes: 5 3 4 2\n"
                b"space directions: (1,0,0) none (0,2,0) (0,0.5,3)\nkinds: domain list domain domain\n"
                b"space origin: (1,2,3)\nencoding: raw\nendian: little\n\n")
            f.write(voxels.tobytes())
        reader = self.readSequence(filePath)
        self.assertEqual(reader.GetNumberOfFrames(), 3)
        for frame in range(3):
            frameImage = reader.GetCachedImage(frame)
            self.assertEqual(frameImage.GetDimensions(), (5, 4, 2))
            np.testing.assert_array_equal(scalarsToArray(frameImage), voxels[:, :, frame, :].ravel())
        expectedIjkToRas = np.array([[-1, 0, 0, -1], [0, -2, -0.5, -2], [0, 0, 3, 3], [0, 0, 0, 1]])
        np.testing.assert_allclose(matrixToArray(invert(reader.GetRasToIjkMatrix())), expectedIjkToRas, atol=1e-6)

    def test_sequence_read_2d_frames(self):
        """Read sequence of 2D frames."""
        rng = np.random.default_rng(6)
        voxels = rng.integers(0, 255, (3, 4, 5, 3)).astype(np.uint8)  # size: rgb=3, x=5, y=4, list=3
        filePath = os.path.join(self.tempDir.name, "2dt.seq.nrrd")
        with open(filePath, "wb") as f:
            f.write(
                b"NRRD0004\ntype: uchar\ndimension: 4\nspace dimension: 2\nsizes: 3 5 4 3\n"
                b"space directions: none (1,0) (0,2) none\nkinds: RGB-color domain domain list\n"
                b"space origin: (1,2)\nencoding: raw\nendian: little\n\n")
            f.write(voxels.tobytes())
        reader = self.readSequence(filePath)
        self.assertEqual(reader.GetNumberOfFrames(), 3)
        self.assertEqual(reader.GetVoxelVectorType(), vtkITK.vtkITKImageWriter.VoxelVectorTypeColorRGB)
        for frame in range(3):
            frameImage = reader.GetCachedImage(frame)
            self.assertEqual(frameImage.GetDimensions(), (5, 4, 1))
            np.testing.assert_array_equal(scalarsToArray(frameImage), voxels[frame].reshape(-1, 3))
        # Frames are single-slice volumes
        expectedIjkToRas = np.array([[-1, 0, 0, -1], [0, -2, 0, -2], [0, 0, 1, 0], [0, 0, 0, 1]])
        np.testing.assert_allclose(matrixToArray(invert(reader.GetRasToIjkMatrix())), expectedIjkToRas, atol=1e-6)

    def test_sequence_read_negative_spacing(self):
        """Negative spacing is made positive by flipping the axis direction."""
        rng = np.random.default_rng(7)
        voxels = rng.integers(0, 1000, (3, 2, 4, 5)).astype(np.int16)  # size: x=5, y=4, z=2, list=3
        filePath = os.path.join(self.tempDir.name, "negativespacing.seq.nrrd")
        with open(filePath, "wb") as f:
            f.write(
                b"NRRD0004\ntype: short\ndimension: 4\nsizes: 5 4 2 3\n"
                b"spacings: -1.5 2 3 nan\nkinds: domain domain domain list\nencoding: raw\nendian: little\n\n")
            f.write(voxels.tobytes())
        reader = self.readSequence(filePath)
        self.assertEqual(reader.GetNumberOfFrames(), 3)
        for frame in range(3):
            frameImage = reader.GetCachedImage(frame)
            self.assertEqual(frameImage.GetDimensions(), (5, 4, 2))
            np.testing.assert_array_equal(scalarsToArray(frameImage), voxels[frame].ravel())
            self.assertEqual(frameImage.GetSpacing(), (1.5, 2.0, 3.0))
        # The first axis points to LPS -x direction, which is RAS +x
        expectedIjkToRas = np.array([[1.5, 0, 0, 0], [0, -2, 0, 0], [0, 0, 3, 0], [0, 0, 0, 1]])
        np.testing.assert_allclose(matrixToArray(invert(reader.GetRasToIjkMatrix())), expectedIjkToRas, atol=1e-6)

    def test_sequence_writer_mismatching_frames(self):
        """Frames with different dimensions are reported as error."""
        images = [createImage(vtk.VTK_SHORT, 1), createImage(vtk.VTK_SHORT, 1, dimensions=(4, 4, 3))]
        errorCatcher = ErrorCatcher()
        writer = vtkITK.vtkITKImageSequenceWriter()
        writer.AddObserver(vtk.vtkCommand.ErrorEvent, errorCatcher)
        for image in images:
            writer.AddInputDataObject(0, image)
        writer.SetFileName(os.path.join(self.tempDir.name, "mismatch.seq.nrrd"))
        rasToIjk = invert(self.ijkToRas)  # the writer does not keep a reference to the matrix
        writer.SetRasToIJKMatrix(rasToIjk)
        writer.Write()
        self.assertTrue(errorCatcher.errorReported)


class ErrorCatcher:
    def __init__(self):
        self.errorReported = False

    def __call__(self, caller, event):
        self.errorReported = True


if __name__ == "__main__":
    unittest.main()
