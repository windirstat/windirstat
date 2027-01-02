<a name="windirstat-2.10.x"></a>
# WinDirStat 2.10.x

Enhancements
- Improved elevated NTFS drive scan performance by building the tree directly from the MFT

<a name="windirstat-2.10.9"></a>
# WinDirStat 2.10.9

Enhancements
- Added a download fallback for MSI upgrades when the original installer is missing
- Added a Portable label to the window title in portable mode (thanks @harryytm)
- Added a scan command to the Explorer folder background menu
- Added Open in New Instance for folders and drives (thanks @harryytm)
- Added animated zoom to the treemap, sunburst, and flame graph (thanks @harryytm)
- Added color-coded breadcrumbs to the flame graph (thanks @harryytm)
- Added forced portable mode via `-portable.exe` (thanks @harryytm)
- Added incomplete scan markers to results and reports
- Added native WSL 2 scanning and virtual disk inspection (thanks @yutamago)
- Added recovery confidence ratings and preselected the scanned volume when available
- Added scans and cleanup for S3-compatible storage, Azure Blob, and WebDAV
- Added saved cloud storage connections
- Added Select in All Files (`Ctrl+T`) (thanks @harryytm)
- Added support for queuing deletions
- Added support for writing CSV reports to standard output (thanks @elsoran)
- Added type-ahead search and drag selection in lists (thanks @harryytm)
- Added Windows Run support for MSI and Store installations
- Allowed pasting multiple folder paths (thanks @harryytm)
- Combined Explorer selections into one scan
- Improved Italian translation (thanks @bovirus)
- Improved NTFS scan, search, duplicate hashing, and export performance
- Improved refresh performance for large scans and selections (thanks @djdomi)
- Improved UI responsiveness during initial NTFS scanning
- Improved visualization context menu consistency
- Opened files from elevated sessions through Explorer when desktop permissions allow
- Raised the scan thread limit on systems with over 16 logical processors (thanks @djdomi)
- Reduced memory usage for NTFS scans, the file tree, and the Largest Files view
- Reduced hard drive seeks when the NTFS master file table is fragmented (thanks @kanevbg)
- Restored optional grouping under `<Files>` in the file tree
- Sped up file tree navigation, scrolling, and graph rendering

Bug Fixes
- Corrected checkbox background colors
- Corrected clipping in dialogs and Storage Analytics at large text sizes (thanks @djdomi)
- Corrected clipping of file and extension icons
- Corrected crashes when updating the file tree
- Corrected CSV imports with more than 255 columns
- Corrected Ctrl-click deselection in graph views
- Corrected dark mode tooltips and font sizing in tooltips and toolbars (thanks @harryytm)
- Corrected directory filtering and regex-based extension exclusions
- Corrected duplicate detection with cryptographic hashes on Windows 7 and Server 2008 R2
- Corrected error handling and exit codes for command-line exports
- Corrected file sizes, timestamps, and filtering after refresh
- Corrected file timestamps across daylight saving time transitions (thanks @Claniel)
- Corrected File Watcher status when monitoring fails to start
- Corrected folder date calculations to use the newest file in each subtree
- Corrected handling of malformed CSV/JSON reports
- Corrected missing file extensions in MTP scans
- Corrected NTFS scans skipping records with 42-byte headers (thanks @harryytm)
- Corrected overlapping treemap rectangles
- Corrected progress dialogs closing prematurely on Enter
- Corrected scaled button repainting on text and style changes (thanks @harryytm)
- Corrected scan cancellation during startup
- Corrected scans ending prematurely when paused
- Corrected shell operations continuing after cancellation (thanks @djdomi)
- Corrected silent failures when saving scan results
- Corrected stale scan results after emptying the Recycle Bin
- Corrected stale toolbar commands after scans
- Corrected Storage Analytics rounding errors in default rates and unit conversions
- Prevented concurrent writes while making files sparse
- Protected unscanned and replaced files during deletion and handled read-only files
- Rechecked NTFS metadata and allocation before finalizing recovery
- Removed obsolete uninstall entries during MSI upgrades
- Restored the last scanned folder and scrolled to the prior drive selection in the picker
- Verified all file streams before hardlink replacement

<a name="windirstat-2.9.3"></a>
# WinDirStat 2.9.3

Enhancements
- Improved NTFS direct volume scanning performance
- Reduced memory usage in File Watcher
- Reduced memory allocations during file enumeration and path filtering

Bug Fixes
- Corrected list column alignment when scrolling horizontally

<a name="windirstat-2.9.2"></a>
# WinDirStat 2.9.2

Enhancements
- Added deleted file recovery for FAT12, FAT16, and FAT32 volumes
- Added original filename and path detection for Recycle Bin recovery
- Improved duplicate view responsiveness for large duplicate groups
- Improved progress reporting and cancellation when creating sparse files (thanks @harryytm)
- Improved General settings page layout (thanks @harryytm)
- Improved Storage Analytics translations across supported languages

Bug Fixes
- Corrected list column widths and order not being restored after restart
- Corrected window and column settings not being saved before administrator restart
- Corrected column resizing ignoring disabled autosizing or revealing hidden columns
- Corrected sorting and navigation with hidden or reordered columns
- Corrected tooltip rendering and dialog column widths after font changes
- Corrected filtering tooltips retaining outdated examples after changing regex mode
- Corrected pane visibility and resizing across window layouts
- Corrected menu, checkbox, and radio button scaling with the font size setting
- Corrected an assertion when rendering very small squarified treemap regions
- Corrected refresh crashes and preserved matching search results after refreshing items
- Corrected directory regular expressions losing escape sequences
- Corrected crashes when loading malformed settings or CSV/JSON reports
- Corrected treemap height slider labels and settings persistence
- Corrected NTFS scans skipping valid files after encountering damaged records
- Corrected MSI upgrades across installation languages

Miscellaneous
- Changed application license to GPL v3 or later

<a name="windirstat-2.9.0"></a>
# WinDirStat 2.9.0

Enhancements
- Added selection of multiple individual folders (thanks @djdomi)
- Added scanning support for MTP portable devices
- Added volume / free space stats for administrative share drive paths
- Added size proportion tooltips showing percentages of the total scan and parent folder
- Added configurable font / toolbar scaling with Windows text size support
- Added support for an arbitrary number of custom cleanups
- Added greater-than / less-than comparisons for file size and age exclusions
- Added style presets for treemap visualization
- Added cancellation support while loading NTFS MFT records
- Added optional sparse hashing for duplicate detection in files over 64 MiB
- Added live path filtering with regular expressions in File Watcher
- Added search filters for size ranges, item type, and owner (thanks @djdomi)
- Added size totals for search results
- Added option to display seconds in timestamps
- Added deleted file recovery for NTFS and exFAT volumes
- Added free / unknown space labels to sunburst and flame graphs
- Added option to exclude Dropbox "ignored" files and folders (thanks @djdomi)
- Added Arabic translation (thanks @Alhlhli, @harryytm)
- Added Hindi translation for the application and installer
- Improved hardlink processing performance and memory usage
- Improved scanning, tree update, and file watcher performance through batched updates
- Improved duplicate file and largest file tracking performance using incremental updates
- Improved memory usage and responsiveness in Permissions and Storage Analytics views
- Reduced memory usage for large scans and tree views
- Improved visualization backgrounds and placeholders to match light and dark modes
- Improved Advanced settings page layout (thanks @harryytm)
- Improved legacy Windows OS compatibility when using modern build tools
- Improved Simplified Chinese translation (thanks @wcxu21)
- Improved Traditional Chinese (Hong Kong) translation (thanks @harryytm)
- Improved Italian translation (thanks @bovirus)
- Improved translation grammar and keyboard mnemonics across supported languages
- Migrated the UI framework from MFC to native Win32/GDI (reduced executable size)

Bug Fixes
- Corrected hardlink deduplication overwriting files for multiple selected hash groups
- Corrected hardlink size accounting and references after refreshing or removing files
- Corrected size proportion sorting with Pacman animation size modes
- Corrected inflated sizes for WSL pseudo-files accessed through network shares
- Corrected clipped comparison controls in filtering settings (thanks @harryytm)
- Corrected progress dialog flickering during text updates
- Corrected toolbar buttons displaying unrelated tooltip text
- Corrected a crash when requesting administrator elevation
- Corrected lost scan settings after administrator restart
- Corrected crashes on custom cleanup errors
- Corrected scan completion stalls during memory cleanup
- Corrected Remove Empty Folders potentially removing reparse point targets
- Corrected folder counts and zoom state after removing multi-root scan targets
- Corrected invalid attributes being lost when loading CSV/JSON results
- Corrected WinGet upgrades for MSI installations using non-English locales
- Corrected language IDs and text encoding in localized MSI installers
- Corrected opening properties for "This PC" items (thanks @harryytm)
- Corrected directory enumeration in recursive user-defined cleanups
- Corrected directory modification timestamps being overwritten during parallel scans
- Corrected potential race condition when releasing MFT indexes during scan cancellation
- Corrected unresponsive drives blocking drive selection and elevated drive mapping
- Corrected extensions pane remaining collapsed when restored
- Corrected folder expansion during active scans
- Corrected indentation for deeply nested directories
- Corrected Permissions view actions to resolve items in the current scan
- Corrected pending File Watcher operations being released before cancellation completes
- Corrected NTFS file references losing their sequence numbers
- Corrected shadow copy menu when running without administrator privileges
- Restored support for volume path formats (thanks @harryytm)

<a name="windirstat-2.8.0"></a>
# WinDirStat 2.8.0

Enhancements
- Added flame graph as an alternative visualization view (thanks @P403n1x87)
- Added sunburst graph as an alternative visualization view
- Added Hilbert and Moore treemap visualization layouts
- Added additional window layouts
- Added per-user Explorer context menu registration
- Added configurable process CPU and I/O priority
- Added absolute/relative percentage display modes
- Added confirmation prompt for potentially destructive actions
- Added list-header column choosers
- Added File Watcher toolbar controls
- Added cancellable file hashing progress (thanks @harryytm)
- Added folder frames color customization and draw threshold (thanks @harryytm)
- Improved populating large message box lists (thanks @harryytm)
- Improved File Watcher defaults and autoscroll behavior (thanks @harryytm)
- Improved percentage progress messages
- Improved message box dialog performance for massive lists (thanks @harryytm)
- Improved logical/physical size menu item generalization
- Improved font refresh behavior after settings changes
- Improved remote volume scanning performance using smaller buffers
- Modernized locale string retrieval functions (thanks @harryytm)

Bug Fixes
- Corrected archive compatibility issues
- Corrected indeterminate progress dialog repainting
- Corrected layout view type identifiers (thanks @harryytm)
- Corrected menu mnemonic conflicts across translations
- Corrected OLE dependency on context menu
- Corrected optional pane resizing across window layouts
- Corrected shell context menu clipboard operations
- Corrected some argument passing issues
- Corrected time accounting when scan is paused
- Corrected keyboard focus navigation between data panes
- Restored the option to hide the visualization pane

<a name="windirstat-2.7.0"></a>
# WinDirStat 2.7.0

Enhancements
- Added Storage Analytics and cost optimization view
- Added permissions scanning and export capabilities
- Added window layout chooser for the main panes
- Added tools to remove empty folders and change folder dates to last change
- Added folder frames option to treemap visualization
- Added multilingual support for MSI installer
- Added file deletion warning before profile deletions
- Added profile deletion progress tracking
- Added xxHash (XXH3) as a selectable file hashing algorithm
- Added option to group unregistered file extensions
- Added shortcut to launch Microsoft Storage Settings
- Added extension search on double-click in extension list (thanks @harryytm)
- Added selected items count and statistics to status bar (thanks @harryytm)
- Added UTF-8 BOM support for CSV/JSON files
- Improved column width autosizing performance in list and tree views
- Improved progress control rendering and layout behavior
- Improved multi-file operations and multi-selection properties dialog
- Improved CSV/JSON loading performance using buffered reads
- Improved tab spacing in light mode
- Improved Italian translation (thanks @bovirus)

Bug Fixes
- Corrected accelerated scanning on Linux-created NTFS file systems
- Corrected potential crash when scanning root network shares
- Corrected potential shutdown hang or delay after a scan completes
- Corrected potential scan cancellation hang when worker thread is blocked
- Corrected progress bar behavior dropping from 100% back to 99% at scan completion
- Corrected layout alignment and spacing in setting dialogs
- Corrected localization language fallback logic regression (thanks @harryytm)
- Corrected various other minor issues

Miscellaneous
- Added MSIX bundle publishing support in WinGet
- Updated build script to default to the beta configuration after a short delay

<a name="windirstat-2.6.2"></a>
# WinDirStat 2.6.2

Enhancements
- Improved extension-checking performance during scan
- Improved icon-loading behavior to skip downloads for offline files
- Improved window flashing using non-interactive command line options
- Improved numeric display precision for percentages and sizes
- Improved security by preventing DLL sideloading
- Improved file select and document icons
- Improved Simplified Chinese translation
- Improved treemap rendering on low color depth Remote Desktop

Bug Fixes
- Corrected compression options not showing for a folder-based scan
- Corrected potential crash in file watcher component
- Corrected potential copy/paste path handling in the Select Drives dialog
- Corrected potential COM initialization to occur on the UI thread
- Corrected potential hang for unresponsive drive mappings

<a name="windirstat-2.6.1"></a>
# WinDirStat 2.6.1

Enhancements
- Improved gear, pause, filter, and refresh icon rendering
- Improved icon lookups on latent networks
- Improved treemap rendering performance

Bug Fixes
- Corrected some glyphs not rendering on Windows 7
- Corrected potential compressed size detection issue 
- Corrected potential reparse point enumeration issues
- Corrected file-based exclusions context menu option
- Corrected potential race condition during icon rendering
- Corrected minor handle leak in drive selection dialog
- Corrected potential crash when excluding reserved files
- Corrected Windows Store manifest generation issues
- Addressed folders not appearing in search results

<a name="windirstat-2.6.0"></a>
# WinDirStat 2.6.0

Enhancements
- Improved treemap navigation, zooming, and context-menu behavior
- Improved FileTreeView keyboard navigation and scroll-to-selection behavior
- Improved selection handling when sorting file-tree results
- Improved Select Drives dialog layout and local-drive display
- Added double-click scan behavior in the Select Drives dialog
- Added include filters and file age filtering
- Added filter exclusion context-menu actions
- Added pruning for previous-folder history
- Added larger toolbar icon support and runtime-generated toolbar icons
- Added Settings button to toolbar
- Improved toolbar rendering with Unicode glyph support
- Added selectable file hash algorithms
- Increased size and percentage display precision
- Changed subtree percentage display to size proportion terminology
- Added JSON support for saving/loading scan results and duplicate lists
- Expanded cleanup and system-tool handling
- Improved localization resources and multiple language updates
- Added installer option to add WinDirStat to the system PATH, disabled by default
- Removed OLE dependency to allow execution on Server Core
- Various performance, memory, and internal refactoring improvements

Bug Fixes
- Corrected custom folder icon resolution failures
- Corrected extension column autosizing issues
- Corrected extension calculations after refresh
- Correct legacy uninstall registry key removal
- Addressed selection regressions in owner-data tree/list handling
- Corrected drive handling when volume names or trailing slashes are missing
- Corrected cloud-duplication-detection warning behavior
- Corrected clipboard memory handling

Miscellaneous
- Added Microsoft Store MSIX packaging support
- Added Chocolatey release publishing automation
- Microsoft Windows Server Core now supported
- Microsoft Windows 7 supported again
- Microsoft Windows Server 2008 R2 supported again

## Breaking Changes
- Command line options for saving and loading have changed (see Wiki)

<a name="windirstat-2.5.0"></a>
# WinDirStat 2.5.0

Enhancements
- Added dark mode
- Added direct NTFS MFT scanning option
- Added hardlink tracking
- Added progress dialogs for long-running operations
- Added ability to search scan results
- Added ability to auto-search from extensions menu
- Added ability to move files
- Added ability to compute and display file hashes
- Added ability to save duplicate files to CSV file
- Added elevation eligibility detection and prompting
- Added new keyboard shortcuts
- Added previous folder tracking history
- Added option to launch programs and features applet
- Added option to optimize virtual hard disk files
- Added command line scanning options
- Added dism analyze option
- Added option to toggle Explorer context menu within application
- Added automatic copying of drive mapping when launched as admin
- Enhanced DPI awareness
- Changed sizes to use binary prefixes
- Changed treemap ability to show logical or physical sizes
- Changed file scan output to be sorted by path
- Changed column autosize to respect header width
- Changed volume display to show free, total, and percentages
- Changed compression option to recurse directories
- Changed CSV file output to be sorted by path
- Improved command-line parsing for target directory
- Improved delete and empty folder interface behaviors
- Improved various translations
- Added Swedish translation
- Added Japanese translation
- Added Turkish translation
- Various performance enhancements

Bug Fixes
- Corrected icon caching issues that could result in freezing
- Corrected exclusion case sensitivity selection for filtering
- Corrected extension colorization not working on file load
- Corrected highlight offset when not zoomed
- Corrected Explorer selection in treemap view
- Corrected potential crash when exiting program
- Corrected last-sibling node rendering
- Various other minor bug fixes

Miscellaneous
- Microsoft Windows 7 no longer supported
- Microsoft Windows Server 2008 R2 no longer supported
- ARM 32-Bit builds no longer supported
- CSV files created with previous versions will not be loadable

<a name="windirstat-2.2.2"></a>
# WinDirStat 2.2.2

## Enhancements
- Traditional Chinese language support (thanks @harryytm)
- Korean language updates (thanks @VenusGirl)
- Gray out user defined submenu if none are present
- Basic support for scanning \\\\?\\Volume{GUID} formatted paths
- Fallback deletion for hiberfil.sys 
- Various performance enhancements

## Bug Fixes
- Corrected hash entry inconsistencies in duplicate viewer
- Corrected tallying of physical sizes in duplicate viewer
- Corrected treemap zoomed view hit detection and highlighting
- Corrected treemap custom grid color not being applied

<a name="windirstat-2.2.1"></a>
# WinDirStat 2.2.1

## Enhancements
* Added "Largest Files" tab to the interface
* Increased the number of colorized extensions in TreeMap
* Added file extension information to duplicate list
* Numerous duplicate detection performance improvements
* Performance improvements when refreshing selected items
* Added Korean language support (thanks @VenusGirl)
* Added cleanup option to disable hibernate (hiberfil.sys)
* Added additional metadata to MSI installer
* Modified chocolatey installer to allow internalization
* Allow production / beta to update each other
* Improved legacy installer cleanup logic

## Bug Fixes
* Fixed missing overlays on some icons (e.g. .lnk files)
* Right-aligned numerical data in columns
* Allow WinDirStat.exe to accept folder as command line argument
* Addressed numerous potential hanging / crashing scenarios
* Addressed copy / paste not always working
* Addressed hiding toolbar and status bar setting persistence

<a name="windirstat-2.1.1"></a>
# WinDirStat 2.1.1

## Enhancements
* Ability to exclude folders by path
* Ability to exclude files by name
* Ability to exclude files by minimum file size
* Scans now stop quicker when requested during duplicate scan
* Slightly reduced executable size
* Better Norwegian translations (thanks @TilKenneth)
* Improved keyboard navigation on the file deletion dialog box
* Cleanup option to empty folder
* Improved file deletion progress indicator
* Display free space percentage next to volume label
* Other translation improvements (thanks @EricPossato, @tferrerm)
  
## Bug Fixes
* Addressed not being able to scan CSC directory
* Addressed not being able to scan SUBST'd drives
* Addressed save/load files on Windows Server 2016 not working
* Addressed hover over treemap not showing filename properly
* Addressed not being able to scan in some Acronis folders

<a name="windirstat-2.0.3"></a>
# WinDirStat 2.0.3

## Enhancements
* Added status pane space usage summation for selected items
* Added attribute display character for sparse file (Z)

## Bug Fixes
* Addressed MSI installer not cleaning up old version properly
* Addressed potential hang when rendering tree icons
* Addressed behavior when calculating size for docker images
* Addressed size format not displaying after setting change 
* Addressed Norwegian language loading Dutch language
* Addressed Portuguese mistranslation (thanks @PedroBittarBarao)
* Addressed various typos in code comments (thanks @NathanBaulch)

<a name="windirstat-2.0.1"></a>
# WinDirStat 2.0.1

## Enhancements
* Multiple item selection
* Scanning performance enhancements
* Duplicate file finder based on file hashes
* Native 64-bit build now available
* Native ARM build now available
* Switched to MSI-based installer
* Menu shortcuts for popular native cleanup utilities
* Portable settings mode using WinDirStat.ini file
* Export scan results to CSV file
* Compress files using transparent compression capabilities
* Context menu option to display full Explorer context menu
* Context menu option to launch PowerShell
* Right-click explorer menu
* Toolbar icons enhanced
* Long file names are now supported
* Option to relaunch with elevated credentials
* Utilize backup / restore privileges to scan inaccessible files
* Pacman drawing enhancements
* Resolution scaling improvements
* Reparse point scanning exclusions
* Per-drive scanning multithreading
* Column to display file owner
* Column to distinguish logical versus physical allocation
* Built-in alternate language translations
* Shell menu entry (legacy menu only)
* Numerous bug fixes
    
## Breaking Changes / Removed Features
* Non-default settings from 1.x will have to be set again
* Removed Files pseudo folder
* Removed option to email owner
* Removed help files
