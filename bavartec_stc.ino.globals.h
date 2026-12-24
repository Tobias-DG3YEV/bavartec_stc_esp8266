/*@create-file:build.opt@
-DATOMIC_FS_UPDATE
*/

// ATOMIC_FS_UPDATE has to reach the core, a #define in the sketch does not. With
// it a data (file system) update is written to free flash, its signature is
// checked, and only then is it copied over the old one.
