# Changelog
All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
* Added median, median absolute deviation, first and third quartiles, and interquartile range for image and region statistics and region spectral profiles ([#1421](https://github.com/CARTAvis/carta-backend/issues/1421)).

### Fixed
* Fixed gaps in closed contours at some contour rounding factors ([#1736](https://github.com/CARTAvis/carta-backend/issues/1736)).
* Fixed key clash affecting some cached channel histograms and stats ([#1651](https://github.com/CARTAvis/carta-backend/issues/1651)).
* Fixed backend crash from concurrent access to region statistics, histogram and spectral profile caches, and to the open files and spectral requirements of regions ([#1641](https://github.com/CARTAvis/carta-backend/issues/1641), [#1670](https://github.com/CARTAvis/carta-backend/issues/1670), [#1676](https://github.com/CARTAvis/carta-backend/issues/1676), [#1683](https://github.com/CARTAvis/carta-backend/issues/1683), [#1700](https://github.com/CARTAvis/carta-backend/issues/1700)).
* Fixed the spectral profile of a region in an HDF5 image after the region changes but keeps its bounding box ([#1723](https://github.com/CARTAvis/carta-backend/issues/1723)).
* Fixed wrong HDF5 region spectral profiles and PV images: a computed Stokes calculated after one of its Stokes, a PV image with a spectral range, and a profile after a failed read ([#1718](https://github.com/CARTAvis/carta-backend/issues/1718)).
* Fixed backend crash when an HDF5 image is saved while its region data are calculated, and the file staying open after the image is closed.
* Fixed backend crash and wrong region statistics when several computed Stokes are calculated at the same time.
* Fixed the frontend failing to load and save preferences, layouts, snippets and workspaces when the backend runs with `no_database`, and offering to save them in `read_only_mode` ([#1702](https://github.com/CARTAvis/carta-backend/issues/1702)).
* Fixed HDF5 flux density in region spectral profiles and image statistics ignoring the image unit, and flux density for units such as Jy.beam-1 ([#1716](https://github.com/CARTAvis/carta-backend/issues/1716)).
* Fixed region export changing the mask used for matched-image statistics.
* Fixed wrong values in the columns after a bit or variable-length column of a FITS catalog (B004).
* Fixed crash and wrong values when opening FITS catalogs with damaged or empty columns.
* Fixed the vector overlay and cursor of the first image after a reconnect with several images open ([#1543](https://github.com/CARTAvis/carta-backend/issues/1543), B014).
* Fixed wrong colours around infinite pixels in raster images (B017).
* Fixed missing tiles after stopping an animation while another image is active (B018).
* Fixed crashes when starting or restarting an animation (B019).
* Fixed a matched image keeping the region statistics, histogram and contours of the previous channel when an animation is stopped (B057).
* Fixed an animation running at up to double speed when stop and play are pressed quickly (B061).
* Fixed animations with matched images ignoring the polarization they should play (B178).
* Fixed crash when an animation asks for a polarization that is not in its list (B365).
* Fixed crash when requesting the histogram of a channel that the image does not have (B335).
* Fixed false contours, and a crash for very wide images, when an image has a single row or is smoothed to one ([#1753](https://github.com/CARTAvis/carta-backend/issues/1753), B343).
* Fixed the first point of contours that start at the top edge of the image being misplaced ([#1753](https://github.com/CARTAvis/carta-backend/issues/1753), B160).
* Fixed FITS catalogs that were cut off being opened with zeros for the missing rows (B045).
* Fixed names in FITS catalogs being shown with leftover characters at their end (B151).
* Fixed backend crash on `.fits.gz` headers with text that looks like a very large number, such as `1E0657-56` (B002).
* Fixed backend crash on `.fits.gz` images with an empty header card (B012).
* Fixed backend crash when selecting a compressed FITS image with RR, LL, XX or YY planes (B013).
* Fixed wrong Stokes values and a backend crash with vector overlays for images whose Stokes axis `CTYPE` comes after its other header cards, such as those written by astropy (B020).
* Fixed fractional and Stokes I thresholded vector overlays showing wrong values for images without Stokes I. They are now refused (B020).
* Fixed memory growth and slow region spectral profiles and statistics for compressed integer FITS images with a `BLANK` value (B320).
* Fixed backend crash or wrong image when the temporary folder already has a file or folder with the name of a large compressed FITS image (B323).
* Fixed backend crash when a FITS file has an image that can't be opened, such as an empty one, after one that can (B326).
* Fixed backend crash when selecting a compressed FITS image with AIPS beam support on, if its history mentions a beam in an unknown form (B328).
* Fixed high memory use or crash when selecting a `.fits.gz` image with an invalid length of the Stokes axis in its header.
* Fixed numbers in FITS headers losing their last digit when a slash follows them directly (B046).
* Fixed crash when loading a hypercube with an incomplete `.fits.gz` file (B333).
* Fixed the backend freezing when a `.fits.gz` image that is damaged near its start is opened (B334).
* Fixed the backend freezing when a `.fits.gz` cube is cut off inside its table of beams (B342).
* Fixed high memory use, and the backend not answering meanwhile, when loading HDF5 cubes as a hypercube (B339).
* Fixed a buffer overflow when a FITS file can't be opened (B249).
* Fixed the wrong message for `.fits.gz` images with more than four axes (B290).
* Fixed crash when opening or clicking a FITS image with more than about a million header lines (B361).
* Fixed images with the unit `DEGREES` not opening, or being shown with the unit `degS` (B170).
* Fixed the backend freezing or crashing when an HDF5 or CASA image with a very long pixel unit is selected (B360).
* Fixed the frequency and velocity ranges of `.fits.gz` cubes in the file browser being one channel off (B281).
* Fixed `.fits.gz` velocity cubes without a rest frequency giving an error in the file browser (B162).
* Fixed the first line of the file information of `.fits.gz` images being labelled `Has Name` (B285).
* Fixed the wrong size in the file information of `.fits.gz` images with a keyword such as `NAXIS2B` (B293).
* Fixed the reference position in degrees being rounded in the file information (B152).
* Fixed header texts of `.fits.gz` images being cut at an equals sign in the file browser (B153).
* Fixed header comments being shown as values in the file browser for `.fits.gz` images (B286).

### Changed
* Updated workspace validation to schema v2 ([#1629](https://github.com/CARTAvis/carta-backend/issues/1629)).
* Updated the code format check from clang-format 14 to clang-format 23.1.2 ([#1462](https://github.com/CARTAvis/carta-backend/issues/1462)).

## [6.0.1]

### Fixed
* Better validation of compressed fits header entries ([GHSA-rj63-8rfv-2526](https://github.com/advisories/GHSA-rj63-8rfv-2526)).
* Clean region names and other style strings before export ([GHSA-9h7p-x8x2-mq9p](https://github.com/advisories/GHSA-9h7p-x8x2-mq9p)).
* Validate layout, snippet and workspace names ([GHSA-2q5w-89c2-9r6x](https://github.com/advisories/GHSA-2q5w-89c2-9r6x)).
* More robust enforcement of top-level folder ([GHSA-rpm4-m3hp-vx59](https://github.com/advisories/GHSA-rpm4-m3hp-vx59)).
* Validate requested PV spectral range ([GHSA-75w3-hjvr-cm3w](https://github.com/advisories/GHSA-75w3-hjvr-cm3w)).
* Restrict name format of local FITS images, beams tables and catalogs ([GHSA-4rwp-rm76-7q4x](https://github.com/advisories/GHSA-4rwp-rm76-7q4x)).
* Normalize working directory before serving requests ([GHSA-wff5-p6gr-4hxg](https://github.com/advisories/GHSA-wff5-p6gr-4hxg)).
* Fixed incorrect scientic notation parsing ([#1632](https://github.com/CARTAvis/carta-backend/issues/1632)).
* Fixed error importing incorrect region name from a CRTF region file ([#1626](https://github.com/CARTAvis/carta-backend/issues/1626)).
* Fixed incorrect mipmaps used in channel map ([#1687](https://github.com/CARTAvis/carta-backend/issues/1687)).
* Fixed regression that prevented calculation of image stats for computed Stokes ([#1652](https://github.com/CARTAvis/carta-backend/issues/1652)).
* Fixed region spectral profiles for computed Stokes ([#1684](https://github.com/CARTAvis/carta-backend/issues/1684)).
* Interim fix for channel histogram and stats cache key clash ([#1651](https://github.com/CARTAvis/carta-backend/issues/1651)).
* Fixed race condition between region converter creation and cache invalidation during concurrent region conversions ([#1639](https://github.com/CARTAvis/carta-backend/issues/1639)).

## [6.0.0]

### Fixed
* Fixed error opening HDF5 image with degenerate undefined Stokes axis ([#1594](https://github.com/CARTAvis/carta-backend/issues/1594)).
* Fixed duplicate data appearing in wide field polyline spatial profiles ([#1604](https://github.com/CARTAvis/carta-backend/issues/1604)).

### Changed
* Refactored loader factory to return smart pointers to loaders ([#1597](https://github.com/CARTAvis/carta-backend/pull/1597)).

## [6.0.0-beta.1]

### Fixed
* Fixed linker error during unit test build on some platforms ([#1481](https://github.com/CARTAvis/carta-backend/issues/1481)).
* Fixed NaN values in FITS image with BLANK header keyword ([#1492](https://github.com/CARTAvis/carta-backend/issues/1492)).
* Fixed region histogram for image Stokes after computed Stokes ([#1522](https://github.com/CARTAvis/carta-backend/issues/1522)).
* Fixed vector overlay not updating after session resume ([#1543](https://github.com/CARTAvis/carta-backend/issues/1543)).
* Fixed cursor/region spatial profiles during animation ([#1558](https://github.com/CARTAvis/carta-backend/issues/1558)).

### Changed
* Standardized use of float and double NaN (Not a Number) ([#1502](https://github.com/CARTAvis/carta-backend/issues/1502)).
* Moved region import/export implementation to new subdirectory ([#1505](https://github.com/CARTAvis/carta-backend/issues/1505)).
* Moved region histogram implementation to analysis subdirectory ([#1509](https://github.com/CARTAvis/carta-backend/issues/1509)).
* Moved region statistics implementation to analysis subdirectory ([#1512](https://github.com/CARTAvis/carta-backend/issues/1512)).
* Full file path was added to the error message due to non-existing/non-readable file ([#1354](https://github.com/CARTAvis/carta-backend/issues/1354)).
* Moved region spatial profile implementation to analysis subdirectory ([#1515](https://github.com/CARTAvis/carta-backend/issues/1515)).
* Removed runtime image generation from unit tests ([#1489](https://github.com/CARTAvis/carta-backend/pull/1489)).
* Removed unused protobuf message wrappers ([#1533](https://github.com/CARTAvis/carta-backend/issues/1533)).

## [5.1.0]

### Fixed
* Fixed crash in ICD channel map test with ASAN enabled ([#1518](https://github.com/CARTAvis/carta-backend/issues/1518)).
* Fixed fetching of region data for other Stokes ([#1551](https://github.com/CARTAvis/carta-backend/issues/1551)).
* Fixed deletion of resumed session from message task threads ([#1537](https://github.com/CARTAvis/carta-backend/issues/1537)).
* Don't reallocate memory for image cache unnecessarily ([#1508](https://github.com/CARTAvis/carta-backend/pull/1508)).

### Changed
* Excluded image cache data from core dumps on supported platforms ([#1506](https://github.com/CARTAvis/carta-backend/pull/1506)).
* Updated for compatibility with latest carta-casacore using CASA 6.7.2 ([#1499](https://github.com/CARTAvis/carta-backend/issues/1499)).

## [5.0.2]

### Fixed
* Fixed bug in region spectral profile with flux density statistic ([#1493](https://github.com/CARTAvis/carta-backend/issues/1493)).

## [5.0.1]

### Fixed
* Fixed bugs in database validation error handling which caused preferences to be wiped, and corrected preferences schema ([#1485](https://github.com/CARTAvis/carta-backend/issues/1485)).

## [5.0.0]

### Added
* Add support for generating initial values for multiple Gaussian image fitting ([#2095](https://github.com/CARTAvis/carta-frontend/issues/2095)).

### Fixed
* Fix empty response to HTTP request with underscores in header names ([#1406](https://github.com/CARTAvis/carta-backend/issues/1406)).
* Fix scripting being unable to find resumed session ([#1416](https://github.com/CARTAvis/carta-backend/issues/1416)).
* Fix spatial profile for point region in matched image ([#1405](https://github.com/CARTAvis/carta-backend/issues/1405)).
* Fix casacore reformatting GILDAS unit ([#1423](https://github.com/CARTAvis/carta-backend/issues/1423)).
* Fix removing single beam defined in BEAMS table not in headers ([#1432](https://github.com/CARTAvis/carta-backend/issues/1432)).
* Fix crash when animator is started while PV preview is active ([#1441](https://github.com/CARTAvis/carta-backend/issues/1441)).
* Fix flux density computation for additional image units including MJy/sr ([#1343](https://github.com/CARTAvis/carta-backend/issues/1343)).
* Fix occasional duplication of sync IDs in messages during image fitting ([#1466](https://github.com/CARTAvis/carta-backend/issues/1466)).
* Fix import of regions from top-level directory ([#1403](https://github.com/CARTAvis/carta-backend/issues/1403)).
* Fix compression artifact issue ([#1447](https://github.com/CARTAvis/carta-backend/issues/1447)).
* Fix applying vector field threshold ([#1415](https://github.com/CARTAvis/carta-backend/issues/1415) and [#1444](https://github.com/CARTAvis/carta-backend/issues/1444)).
* Fix slow response to file list by sending basic info only ([#1435](https://github.com/CARTAvis/carta-backend/issues/1435)).

### Changed
* Bumped uSockets to the latest version while modifying how the uSockets and uWebSockets dependencies are fetched ([#1411](https://github.com/CARTAvis/carta-backend/issues/1411)).

## [5.0.0-beta.1]

### Added
* Add support for PV image generation along a polyline region ([#1341](https://github.com/CARTAvis/carta-backend/issues/1341)).
* Add support for loading remote FITS files from the hips2fits server ([#1379](https://github.com/CARTAvis/carta-backend/issues/1379)).
* Add support for setting rest frequency for moment image generation ([#1385](https://github.com/CARTAvis/carta-backend/issues/1385)).
* Added support for channel maps ([#1186](https://github.com/CARTAvis/carta-backend/issues/1186)).

### Fixed
* Fix crash when loading non-image HDU by URL ([#1365](https://github.com/CARTAvis/carta-backend/issues/1365)).
* Fix crash when parsing FITS header long value ([#1366](https://github.com/CARTAvis/carta-backend/issues/1366)).
* Fix incorrect parsing of SPECSYS value for ATCA FITS header ([#1375](https://github.com/CARTAvis/carta-backend/issues/1375)).
* Fix hdf5 image distortion after animation stops ([#1368](https://github.com/CARTAvis/carta-backend/issues/1368)).
* Fix matched polygon region approximation crash ([#1383](https://github.com/CARTAvis/carta-backend/issues/1383)).
* Fix save image/export regions bug which could cause directory overwrite or deletion ([#1377](https://github.com/CARTAvis/carta-backend/issues/1377)).
* Fix bug in cache slicer transformation which affects some images with rotated axes ([#1389](https://github.com/CARTAvis/carta-backend/pull/1389)).
* Fix bug accessing top (root) folder of file browser ([#2354](https://github.com/CARTAvis/carta-frontend/issues/2354)).
* Fix crash when spatially matching two images ([#1395](https://github.com/CARTAvis/carta-backend/issues/1395)).
* Fix segfault after early exit ([#1382](https://github.com/CARTAvis/carta-backend/issues/1382)).

### Changed
* Move the loader cache to separate files ([#1021](https://github.com/CARTAvis/carta-backend/issues/1021)).
* Improve the code style in HTTP server ([#1260](https://github.com/CARTAvis/carta-backend/issues/1260)).
* Remove program settings equality operators ([#1001](https://github.com/CARTAvis/carta-backend/issues/1001)).
* Normalize the style of guard names in header files ([#1023](https://github.com/CARTAvis/carta-backend/issues/1023)).
* Improved file IDs for generated images ([#1224](https://github.com/CARTAvis/carta-frontend/issues/1224)).
* Store global settings in a singleton class ([#1302](https://github.com/CARTAvis/carta-backend/issues/1302)).
* Move Region code to RegionConverter for maintenance and performance ([#1347](https://github.com/CARTAvis/carta-backend/issues/1347)).
* Improve performance of region spatial profiles and PV image generation ([#1339](https://github.com/CARTAvis/carta-backend/issues/1339)).

## [4.1.0]

### Fixed
* Include casacore log messages in carta log ([#1169](https://github.com/CARTAvis/carta-backend/issues/1169)).
* Fixed the problem of opening old IRAM fits images ([#1312](https://github.com/CARTAvis/carta-backend/issues/1312)).
* Fixed scripting interface and symlink directory issues ([#1283](https://github.com/CARTAvis/carta-frontend/issues/1283), [#1284](https://github.com/CARTAvis/carta-frontend/issues/1284), [#1314](https://github.com/CARTAvis/carta-frontend/issues/1314)).
* Fixed incorrect std calculation when fitting images with nan values ([#1318](https://github.com/CARTAvis/carta-backend/issues/1318)).
* Fixed the hanging problem when deleting a region during the spectral profile process ([#1328](https://github.com/CARTAvis/carta-backend/issues/1328)).

### Changed
* Updated for compatibility with latest carta-casacore using CASA 6.6.0.

## [4.0.0]

### Changed
* Support animation playback with matched images in multi-panel view ([#1860](https://github.com/CARTAvis/carta-frontend/issues/1860)).
* Update the submodule uWebSockets ([#1297](https://github.com/CARTAvis/carta-backend/issues/1297)).

### Fixed
* Prevent the installation of pugixml library files ([#1261](https://github.com/CARTAvis/carta-backend/issues/1261)).
* Fixed spatial profile for polyline in widefield image ([#1258](https://github.com/CARTAvis/carta-backend/issues/1258)).
* Fixed regression failure of HDF5 PV image due to profile caching in the HDF5 loader ([#1259](https://github.com/CARTAvis/carta-backend/issues/1259)).
* Removed duplicate image histogram data sent to the frontend ([#1266](https://github.com/CARTAvis/carta-backend/issues/1266)).
* Fixed FITS header and data errors ([#1233](https://github.com/CARTAvis/carta-backend/issues/1233), [#1265](https://github.com/CARTAvis/carta-backend/issues/1265)).
* Fixed the problem of resuming LEL images ([#1226](https://github.com/CARTAvis/carta-backend/issues/1226)).
* Fixed the case-sensitive of reading BUNIT from a file header ([#1187](https://github.com/CARTAvis/carta-backend/issues/1187)).
* Fixed the crash when reading beam table with 64-bit floats ([#1166](https://github.com/CARTAvis/carta-backend/issues/1166)).
* Fixed region spectral profile from FITS gz image ([#1271](https://github.com/CARTAvis/carta-backend/issues/1271)).
* Fixed the lack of mask for LEL images ([#1291](https://github.com/CARTAvis/carta-backend/issues/1291)).
* Fixed file path to save generated image ([#1252](https://github.com/CARTAvis/carta-backend/issues/1252)).
* Fixed missing tiles issue ([#1282](https://github.com/CARTAvis/carta-backend/issues/1282)).
* Fixed the crash of loading JCMT-SCUBA2 FITS images ([#1301](https://github.com/CARTAvis/carta-backend/issues/1301)).
* Fixed updating the PV preview for a matched image ([#1304](https://github.com/CARTAvis/carta-backend/issues/1304)).

## [4.0.0-beta.1]

### Added
* Added a check of averaging width when calculating line/polyline spatial profiles or PV images ([#1174](https://github.com/CARTAvis/carta-backend/issues/1174)).
* Added support for fitting images with regions, fixed parameters, a background offset, and different solvers; added support for generating model and residual images, estimating progress, and cancelling tasks ([#150](https://github.com/CARTAvis/carta-backend/issues/150)).
* Added PV generator features for spectral range, reversed axes, and keeping previous image ([#1175](https://github.com/CARTAvis/carta-backend/issues/1175), [#1176](https://github.com/CARTAvis/carta-backend/issues/1176), [#1177](https://github.com/CARTAvis/carta-backend/issues/1177)).
* Added a debug config flag for disabling runtime config ([#1213](https://github.com/CARTAvis/carta-backend/issues/1213)).
* Added support to keep previously generated moment images ([#1202](https://github.com/CARTAvis/carta-backend/issues/1202)).
* Added pugixml as a third-party library with the option PUGIXML_COMPACT enabled ([#1217](https://github.com/CARTAvis/carta-backend/issues/1217)).
* Added automatically generated documentation with Doxygen ([#1215](https://github.com/CARTAvis/carta-backend/issues/1215)).
* Added support for loading swapped-axes image cubes ([#1178](https://github.com/CARTAvis/carta-backend/issues/1178)).
* Added support for annotation regions ([#340](https://github.com/CARTAvis/carta-backend/issues/340)).
* Added support for customizing histogram calculations ([#829](https://github.com/CARTAvis/carta-backend/issues/829)).
* Added support for PV preview ([#795](https://github.com/CARTAvis/carta-backend/issues/795)).

### Changed
* Removed CASA CRTF parser for performance and annotation region support ([#1219](https://github.com/CARTAvis/carta-backend/issues/1219)).
* Adjusted image fitting error calculation considering correlated noise; added integrated flux information in the fitting result ([#1277](https://github.com/CARTAvis/carta-backend/issues/1277)).

### Fixed
* Fixed issues with AIPS velocity axis by restoring previous casacore headers ([#1771](https://github.com/CARTAvis/carta-frontend/issues/1771)).
* Fixed error in regions when resuming session. ([#1210](https://github.com/CARTAvis/carta-backend/issues/1210)).
* Fixed crash when exporting matched region ([#1205](https://github.com/CARTAvis/carta-backend/issues/1205), [#1208](https://github.com/CARTAvis/carta-backend/issues/1208)).
* Fixed region import with space in region name ([#1188](https://github.com/CARTAvis/carta-backend/issues/1188)).
* Fixed cfitsio 4.2.0 fits_read_key abort ([#1231](https://github.com/CARTAvis/carta-backend/issues/1231)).
* Fixed failure loading CASA image due to FITS headers error ([#1239](https://github.com/CARTAvis/carta-backend/issues/1239)).
* Fixed incorrect PV image orientation if the cube has projection distortion ([#1244](https://github.com/CARTAvis/carta-backend/issues/1244)).
* Fixed crash following use of an incorrect session ID ([#1248](https://github.com/CARTAvis/carta-backend/issues/1248)).
* Fixed header angle formatting error with non-angle unit ([#1218](https://github.com/CARTAvis/carta-backend/issues/1218)).

## [3.0.0]

### Added
* Added support for image fitting with field of view ([#150](https://github.com/CARTAvis/carta-backend/issues/150)).
* List frequency and velocity in file info for single channel image ([#1152](https://github.com/CARTAvis/carta-backend/issues/1152)).

### Changed
* Enhanced image fitting performance by switching the solver from qr to cholesky ([#1114](https://github.com/CARTAvis/carta-backend/pull/1114)).
* Made HTTP server return a different error code for disabled features ([#1115](https://github.com/CARTAvis/carta-backend/issues/1115)).
* Removed Splatalogue interaction from backend codebase and removed dependency on libcurl ([#994](https://github.com/cartavis/carta-backend/issues/994)).
* Use wrappers to construct protocol buffer messages where possible ([#960](https://github.com/CARTAvis/carta-backend/issues/960)).
* Change the time zone in log messages from local to UTC ([#1151](https://github.com/CARTAvis/carta-backend/issues/1151)).
* Refactor the timer for performance measurements ([#1180](https://github.com/CARTAvis/carta-backend/issues/1180)).

### Fixed
* Stopped calculating per-cube histogram unnecessarily when switching to a new Stokes value ([#1013](https://github.com/CARTAvis/carta-backend/issues/1013)).
* Ensured that HTTP server returns error codes correctly ([#1011](https://github.com/CARTAvis/carta-backend/issues/1011)).
* Fixed crash problems for compressed FITS files ([#999](https://github.com/CARTAvis/carta-backend/issues/999) and [#1014](https://github.com/CARTAvis/carta-backend/issues/1014)).
* Fixed the incorrect STD for images with large pixel values ([#1069](https://github.com/CARTAvis/carta-backend/issues/1069)).
* Fixed incorrect spectral profiles for computed stokes ([#1122](https://github.com/CARTAvis/carta-backend/issues/1122)). 
* Fixed the problem of recognizing FITS gzip files from ALMA Science Archive ([#1130](https://github.com/CARTAvis/carta-backend/issues/1130)).
* Fixed slow loading of FITS image with large number of HISTORY headers ([#1063](https://github.com/CARTAvis/carta-backend/issues/1063)).
* Fixed the DS9 import bug with region properties ([#1129](https://github.com/CARTAvis/carta-backend/issues/1129)).
* Fixed incorrect pixel number when fitting image with nan pixels ([#1128](https://github.com/CARTAvis/carta-backend/pull/1128)).
* Fixed errors on loading images via LEL ([#1144](https://github.com/CARTAvis/carta-backend/issues/1144)).
* Fixed the DS9 import bug with no header line ([#1064](https://github.com/CARTAvis/carta-backend/issues/1064)).
* Fixed incorrect matched region pixel count ([#1108](https://github.com/CARTAvis/carta-backend/issues/1108)).
* Fixed the getstat error on generated image ([#1148](https://github.com/CARTAvis/carta-backend/issues/1148)).
* Fixed file info hang when a CASA image is locked ([#578](https://github.com/CARTAvis/carta-backend/pull/578)).
* Fixed region export failure when no write permission ([#1133](https://github.com/CARTAvis/carta-backend/pull/1133)).
* Fixed HTTP response codes when returning response to PUT requests ([#1157](https://github.com/CARTAvis/carta-backend/issues/1157)).
* Fixed the problem of one-pixel position offset for DS9 regions projections ([#1138](https://github.com/CARTAvis/carta-backend/issues/1138)).
* Fixed crash problems during moments ICD tests ([#1070](https://github.com/CARTAvis/carta-backend/issues/1070)).
* Fixed response when importing region file fails by catching exception ([#1160](https://github.com/CARTAvis/carta-backend/issues/1160)).
* Fixed the crash when trying to load an unsupported image file ([#1161](https://github.com/CARTAvis/carta-backend/issues/1161)).
* Fixed including directories in region file list ([#1159](https://github.com/CARTAvis/carta-backend/issues/1159)).
* Fixed issue where NaN data was read incorrectly from a compressed FITS .fz image ([#1143](https://github.com/CARTAvis/carta-backend/issues/1143)).

## [3.0.0-beta.3]

### Changed
* Removed gRPC service and moved scripting interface to HTTP server ([#1022](https://github.com/CARTAvis/carta-backend/pull/1022)).
* Added more fine-grained commandline flags to enable and disable functions of the HTTP server.
* Optimised performance of image data cache ([#967](https://github.com/CARTAvis/carta-backend/issues/967)).
* Added exit on timeout flag to Linux desktop launcher ([#989](https://github.com/CARTAvis/carta-backend/issues/989)).
* Separated stdout and stderr logging ([#869](https://github.com/CARTAvis/carta-backend/issues/869)).

### Added
* Added moment map generation information to the header of generated images ([#1024](https://github.com/CARTAvis/carta-backend/issues/1024)).
* Added support for creating CASA LEL images dynamically ([#655](https://github.com/CARTAvis/carta-backend/issues/665)).
* Added spatial and spectral range information to the file browser ([#845](https://github.com/CARTAvis/carta-backend/issues/845)).
* Added computed Stokes images and supported the analysis (profiles, contours, statistics, etc.) of them ([#433](https://github.com/CARTAvis/carta-backend/issues/433)).
* Added data type to file info and open complex image with amplitude expression ([#520](https://github.com/CARTAvis/carta-backend/issues/520)).
* Added ability to set a custom rest frequency for saving subimages. ([#918](https://github.com/CARTAvis/carta-backend/issues/918)).
* Added image fitter for multiple 2D Gaussian component fitting ([#150](https://github.com/CARTAvis/carta-backend/issues/150)).
* Added support for a custom carta-casacore script for updating casacore data in a local user directory ([#961](https://github.com/CARTAvis/carta-backend/issues/961)).
* Added support of vector field (polarization intensity/angle) calculations ([#1002](https://github.com/CARTAvis/carta-backend/issues/1002)).
* Added spatial profiles for line/polyline regions ([#796](https://github.com/CARTAvis/carta-backend/issues/796)).

### Fixed
* Fixed problem with backend hanging rather than exiting after all sessions have disconnected ([#988](https://github.com/CARTAvis/carta-backend/pull/988)).
* Fixed handling of NaN values in downsampled spatial profiles ([#987](https://github.com/CARTAvis/carta-backend/pull/987)).
* Removed file id repetition in generated moments or PV images ([#1003](https://github.com/CARTAvis/carta-backend/pull/1003)).
* Fixed linear coordinate conversion for matched images ([#982](https://github.com/CARTAvis/carta-backend/issues/982)).
* Fixed beam position angle unit displayed for CASA images ([#1025](https://github.com/CARTAvis/carta-backend/issues/1025)).
* Fixed crash when saving certain PV images ([#1009](https://github.com/CARTAvis/carta-backend/issues/1009)).
* Ensured that sessions are deleted correctly ([#1048](https://github.com/CARTAvis/carta-backend/pull/1048)).
* Ensured that sessions are correctly assigned unique IDs ([#1049](https://github.com/CARTAvis/carta-backend/pull/1049)).
* Corrected spatial range calculation to account for rotation ([#1050](https://github.com/CARTAvis/carta-backend/issues/1050)).
* Fixed a bug in Stokes animation when playing backwards ([#1053](https://github.com/CARTAvis/carta-backend/pull/1053)).
* Fixed inconsistent behaviour of top level folder setting ([#1089](https://github.com/CARTAvis/carta-backend/issues/1089)).
* Fixed CRTF export bug for labelpos ([#1012](https://github.com/CARTAvis/carta-backend/issues/1012)).
* Fixed DS9 import bug for region parameter with no unit ([#1101](https://github.com/CARTAvis/carta-backend/issues/1101)).
* Fixed offset in center of offset axis of generated PV image ([#1038](https://github.com/CARTAvis/carta-backend/issues/1038)).
* Fixed CARTA FITS image pixel mask for floating-point images.
* Fixed various memory leaks, and several memory errors uncovered by address sanitization.

## [3.0.0-beta.2]

### Changed
* Removed the dependency on Intel TBB library by replacing the TBB mutexes with ones based on standard c++ ones.
* Replaced shared image loader pointer in the session class with a cache for multiple loaders, to avoid concurrency bugs when loading multiple images simultaneously.

### Added
* Added ability to guess file type by extension, rather than content ([#1](https://github.com/CARTAvis/carta/issues/1)).
* Added support for circular/linear polarizations when generating hypercubes ([#942](https://github.com/CARTAvis/carta-backend/issues/942)).
* Added PV image generator for line regions ([#794](https://github.com/CARTAvis/carta-backend/issues/794)).

### Fixed

* Fixed hard crash when attempting to read files within a read-protected directory ([#945](https://github.com/CARTAvis/carta-backend/issues/945)).
* Fixed region histograms for moment images ([#906](https://github.com/CARTAvis/carta-backend/issues/906)).
* Fixed bug of duplicate histogram calculation ([#905](https://github.com/CARTAvis/carta-backend/pull/905)).
* Fixed issues when reading stokes information from the header ([#942](https://github.com/CARTAvis/carta-backend/issues/942)).
* Fixed restoring beam set from HISTORY ([#935](https://github.com/CARTAvis/carta-backend/issues/935)).
* Fixed FITS header bug for dropped keyword index ([#912](https://github.com/CARTAvis/carta-backend/issues/912)).
* Fixed DS9 export bug by increasing precision for degrees ([#953](https://github.com/CARTAvis/carta-backend/issues/953)).

## [3.0.0-beta.1b]

### Fixed

* Fixed control points record for polygon / line / polyline ([#891](https://github.com/CARTAvis/carta-backend/issues/891)).
* Fixed bug causing cube histogram to be generated even if it was available in an HDF5 file ([#899](https://github.com/CARTAvis/carta-backend/issues/899)).
* Fixed bug of mis:wq
sing cursor values for matched images ([#900](https://github.com/CARTAvis/carta-backend/issues/900)).

## [3.0.0-beta.1]

### Added

* Added unit test helper functions for generating FITS and HDF5 test image files.
* Introduced generic JSON object read/write/clearing for the REST API.
* Unit tests for filling spatial profiles.
* Added support for building on aarch64 Linux.
* Added directory info to file lists.
* Added support for using mipmapped datasets in HDF5 files to load downsampled data.
* Added a tile cache for loading full-resolution data from chunked HDF5 files.
* Added mip and range options to spatial profile requests.
* Added support for LINE and POLYLINE regions.
* Added support for fits.gz images using zlib.
* Added ping pong test for spectral line query.
* Added support for boolean columns in tables.
* Added support for Stokes in statistics and histogram widgets.
* Added spatial profile support to point regions.

### Changed

* Browser argument no longer marked as experimental.
* Developer code style scripts consolidated into one.
* Improved custom browser option so that the child process behaves consistently.
* The scripting interface can request a subset of a called action's return value, avoiding possible serialization problems.
* Changed "stokes" to "polarizations" in file info.

### Fixed

* Upgraded to uWebSockets v19.2.0 to fix garbled ICD messages ([#848](https://github.com/CARTAvis/carta-backend/issues/848)).
* Fixed issues with FITS headers processed by casacore ([#460](https://github.com/CARTAvis/carta-backend/issues/460)) by parsing the FITS header or HDF5 attributes directly.
* Added missing setting keyword for the starting folder ([#857](https://github.com/CARTAvis/carta-backend/issues/857)).
* Fixed a crash ([#774](https://github.com/CARTAvis/carta-backend/issues/774)) by adding a mutex lock.
* Improve the speed of HDF5 header parsing ([#861](https://github.com/CARTAvis/carta-backend/issues/861)) by using H5Aiterate2 to iterate over HDF5 attributes.
* Added a fallback legacy heuristic for detecting that HDF5 attributes should be interpreted as boolean.
* Fixed a caching bug affecting images which were changed on disk ([#579](https://github.com/CARTAvis/carta-backend/issues/579)).
* Fixed a wrapper script issue causing an invalid frontend URL to be generated on Linux without network access.

### Security

* Use a constant-time string comparison for checking token equality.
* Added a security token to the gRPC interface.
