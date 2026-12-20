GSCHECK 1 for the Apple IIgs

Can you send one photo from a working IIgs? We want to compare the same
registers on ROM 01 and ROM 3 machines. No Appletini or cable needed.

1. Save your work. Boot GSCHECK.po on the motherboard CPU at normal
   settings. Use a 3.5-inch drive emulator or write the 800 KiB image
   to a spare disk. Writing the image replaces that disk's contents.
   The volume looks empty in Finder. Boot it directly.
2. Check the bottom line with the keyboard and game buttons released.
   Hold Open Apple on the IIgs keyboard and take a photo of the whole
   screen. Tell us if the last value did not change from 00 to 80.
3. Send the photo with your RAM size, boot device and any accelerator
   or expansion cards fitted. No need to change your slot settings.
4. Remove or unmount the test disk and restart the IIgs.

The screen stays up until reset. The test compares I/O reads through
four banks, checks the DMA bank register and two video chip latches,
and displays the reset vector and interrupt entry. MASK bits show
differences on readback. Please report the numbers even if unexpected.

The test restores the three registers it exercises. It writes no disk
blocks, clock settings or battery RAM. It does not test a DMA transfer.
