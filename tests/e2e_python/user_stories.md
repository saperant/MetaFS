# MetaFS User Stories for E2E Testing

## File Operations

### US-1: Add a file via CLI
As a user, I want to add a file to a volume using the CLI so that I can store my documents.
- **Acceptance**: File is stored, can be listed, metadata is preserved

### US-2: Modify a file via CLI
As a user, I want to update an existing file so that I can change its content.
- **Acceptance**: Old version goes to trash, new version is active, both can be recovered

### US-3: Delete a file via CLI
As a user, I want to delete a file so that it's moved to trash.
- **Acceptance**: File disappears from listing, appears in trash, can be undeleted

### US-4: Permanently delete a file
As a user, I want to permanently delete a file so that it cannot be recovered.
- **Acceptance**: File is purged, not in trash, storage is freed

### US-5: Add a file via FUSE
As a user, I want to add a file by copying it to a FUSE mount so that I can use standard file operations.
- **Acceptance**: File appears in MetaFS, can be read back

### US-6: Modify a file via FUSE
As a user, I want to edit a file through the FUSE mount so that changes are saved.
- **Acceptance**: File content is updated, version is tracked

### US-7: Delete a file via FUSE
As a user, I want to delete a file through the FUSE mount so that it's moved to trash.
- **Acceptance**: File is in trash, can be undeleted via CLI

## Folder Operations

### US-8: Create nested folders
As a user, I want to create a hierarchy of folders so that I can organize my files.
- **Acceptance**: All folders exist, can navigate hierarchy

### US-9: Move files between folders
As a user, I want to move files between folders so that I can reorganize.
- **Acceptance**: File is in new folder, not in old folder

### US-10: Delete folder with contents
As a user, I want to delete a folder with files so that everything is moved to trash.
- **Acceptance**: Folder and all contents in trash

## Metadata Operations

### US-11: Set custom metadata
As a user, I want to add custom metadata to files so that I can categorize and search them.
- **Acceptance**: Metadata is stored, can be queried

### US-12: Search by metadata
As a user, I want to find files by their metadata so that I can quickly locate what I need.
- **Acceptance**: Correct files are returned

## Edge Cases

### US-13: Handle duplicate filenames
As a user, I want the system to handle duplicate filenames gracefully so that I don't lose data.
- **Acceptance**: Old file moved to trash, new file stored

### US-14: Handle special characters in filenames
As a user, I want to use filenames with spaces and special characters so that I can organize naturally.
- **Acceptance**: Files created, listed, and retrieved correctly

### US-15: Handle large files
As a user, I want to store large files (1MB+) so that the system is production-ready.
- **Acceptance**: File stored and retrieved without corruption

### US-16: Handle concurrent operations
As a user, I want to perform multiple operations quickly so that the system is responsive.
- **Acceptance**: Operations complete successfully, data integrity maintained

## Maintenance

### US-17: Run fsck
As a user, I want to verify filesystem integrity so that I can detect corruption.
- **Acceptance**: fsck runs, reports no errors for valid data

### US-18: View volume information
As a user, I want to see volume statistics so that I can monitor usage.
- **Acceptance**: Volume info shows correct item count and sizes
