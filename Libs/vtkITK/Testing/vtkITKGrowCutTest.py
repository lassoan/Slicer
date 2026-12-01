import unittest

import numpy as np
import vtk
import vtkITK
from vtk.util import numpy_support

"""
Tests vtkITKGrowCut with different input scalar types and with adding and removing the mask.

To run from the Slicer Python console:

exec(open('/path/to/Slicer/Libs/vtkITK/Testing/vtkITKGrowCutTest.py').read()); unittest.main(argv=["", "-v"], exit=False)
"""

DIMENSIONS = (12, 10, 8)


def createImage(voxels, scalarType):
    image = vtk.vtkImageData()
    image.SetDimensions(DIMENSIONS)
    image.SetSpacing(1.2, 0.8, 2.0)
    image.AllocateScalars(scalarType, 1)
    numpy_support.vtk_to_numpy(image.GetPointData().GetScalars())[:] = voxels.ravel().astype(numpy_support.get_numpy_array_type(scalarType))
    return image


class ErrorCatcher:
    def __init__(self):
        self.errorReported = False

    def __call__(self, caller, event):
        self.errorReported = True


class vtkITKGrowCutTest(unittest.TestCase):
    def setUp(self):
        shape = DIMENSIONS[::-1]
        # Two regions with different intensity
        self.intensity = np.zeros(shape)
        self.intensity[:, :, 6:] = 80
        self.intensity += np.random.default_rng(1).random(shape) * 10
        # One seed in each region
        self.seeds = np.zeros(shape)
        self.seeds[4, 5, 2] = 1
        self.seeds[4, 5, 9] = 2
        # Mask out a slab that crosses both regions
        self.mask = np.zeros(shape)
        self.mask[:, 7:, :] = 3

    def runGrowCut(self, growCut=None, intensityType=vtk.VTK_SHORT, seedType=vtk.VTK_SHORT, mask=None, maskType=vtk.VTK_UNSIGNED_CHAR):
        if growCut is None:
            growCut = vtkITK.vtkITKGrowCut()
        growCut.SetIntensityVolume(createImage(self.intensity, intensityType))
        growCut.SetSeedLabelVolume(createImage(self.seeds, seedType))
        growCut.SetMaskVolume(createImage(mask, maskType) if mask is not None else None)
        growCut.Update()
        scalars = growCut.GetOutput().GetPointData().GetScalars()
        return numpy_support.vtk_to_numpy(scalars).copy() if scalars else None

    def test_result(self):
        result = self.runGrowCut().reshape(self.intensity.shape)
        self.assertTrue(np.all(result[:, :, :6] == 1))
        self.assertTrue(np.all(result[:, :, 6:] == 2))
        maskedResult = self.runGrowCut(mask=self.mask).reshape(self.intensity.shape)
        self.assertTrue(np.all(maskedResult[self.mask != 0] == 0))
        self.assertTrue(np.all(maskedResult[self.mask == 0] == result[self.mask == 0]))

    def test_mask_scalar_types(self):
        """Mask of any scalar type gives the same result: voxels are masked where the mask is non-zero."""
        mask = self.mask.copy()
        mask[0, 0, 0] = -2  # negative values are masked, too
        expected = self.runGrowCut(mask=(mask != 0))
        for maskType in (vtk.VTK_CHAR, vtk.VTK_SHORT, vtk.VTK_UNSIGNED_INT, vtk.VTK_LONG_LONG, vtk.VTK_FLOAT, vtk.VTK_DOUBLE):
            with self.subTest(maskType=maskType):
                np.testing.assert_array_equal(self.runGrowCut(mask=mask, maskType=maskType), expected)

    def test_intensity_scalar_types(self):
        expected = self.runGrowCut()
        for intensityType in (vtk.VTK_UNSIGNED_CHAR, vtk.VTK_UNSIGNED_SHORT, vtk.VTK_INT, vtk.VTK_FLOAT, vtk.VTK_DOUBLE):
            with self.subTest(intensityType=intensityType):
                np.testing.assert_array_equal(self.runGrowCut(intensityType=intensityType), expected)

    def test_seed_scalar_types(self):
        """Seed volume of integer types of at most 32 bits are supported, output has the same scalar type."""
        expected = self.runGrowCut()
        for seedType in (vtk.VTK_CHAR, vtk.VTK_UNSIGNED_CHAR, vtk.VTK_UNSIGNED_SHORT, vtk.VTK_INT, vtk.VTK_UNSIGNED_INT):
            with self.subTest(seedType=seedType):
                growCut = vtkITK.vtkITKGrowCut()
                np.testing.assert_array_equal(self.runGrowCut(growCut, seedType=seedType), expected)
                self.assertEqual(growCut.GetOutput().GetScalarType(), seedType)
        for seedType in (vtk.VTK_SIGNED_CHAR, vtk.VTK_LONG_LONG, vtk.VTK_FLOAT, vtk.VTK_DOUBLE):
            with self.subTest(seedType=seedType):
                growCut = vtkITK.vtkITKGrowCut()
                errorCatcher = ErrorCatcher()
                growCut.AddObserver(vtk.vtkCommand.ErrorEvent, errorCatcher)
                self.assertIsNone(self.runGrowCut(growCut, seedType=seedType))
                self.assertTrue(errorCatcher.errorReported)

    def test_add_remove_mask(self):
        """Adding or removing the mask is applied when the same filter is updated again."""
        expectedUnmasked = self.runGrowCut()
        expectedMasked = self.runGrowCut(mask=self.mask)
        self.assertFalse(np.array_equal(expectedUnmasked, expectedMasked))

        growCut = vtkITK.vtkITKGrowCut()
        np.testing.assert_array_equal(self.runGrowCut(growCut, mask=self.mask), expectedMasked)
        np.testing.assert_array_equal(self.runGrowCut(growCut), expectedUnmasked)
        np.testing.assert_array_equal(self.runGrowCut(growCut, mask=self.mask, maskType=vtk.VTK_SHORT), expectedMasked)


if __name__ == "__main__":
    unittest.main()
