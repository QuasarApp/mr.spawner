# Code style skill

The Mr.Spawner agent follows the code style of the project it works on:

* 4 spaces of indentation, no tabs;
* the Qt classes of the project are preferred over the standard library
  equivalents (`QString` instead of `std::string`, `QList` instead of
  `std::vector`, `QSharedPointer` for the owned objects);
* the header and the implementation file of one class live in the same folder;
* every source file carries the GPLv3 header comment of the project;
* a comment explains WHY the code does what it does, not WHAT it does.

Read the files of the project before changing them and keep the style of the
neighbouring code.