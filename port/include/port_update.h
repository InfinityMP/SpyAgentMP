/**
 * port_update.h - the game's updater (port/src/update/port_update.c).
 *
 * Releases are GitHub releases of InfinityMP/GoldeneyeMP tagged vX.Y.Z (stable)
 * or vX.Y.Z-rcN (alpha), each with a GoldeneyeMP-windows-x86.zip. At start the
 * game asks GitHub for the newest release on the player's channel (SETTINGS >
 * UPDATES, gemp.ini [display] update_alpha). A release build that is behind it
 * says so in a toast; a dev build only shows it on the UPDATES page.
 *
 * Installing: the game downloads the zip into Data/Updates, checks it against
 * the SHA-256 GitHub publishes for the asset, and unpacks it into a staging
 * folder there. GEMP-Updater.exe (port/updater) then waits for the game to
 * close, swaps the files in, and starts the new game. gemp.ini and Data/ (saves,
 * profiles, keys) are never touched.
 *
 * Windows only; elsewhere every state reads PORT_UPD_UNSUPPORTED.
 * Every function is safe from any thread.
 */
#ifndef PORT_UPDATE_H
#define PORT_UPDATE_H

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    PORT_UPD_UNSUPPORTED = 0,   /* not on this platform, or GE_NOUPDATE=1 */
    PORT_UPD_IDLE,              /* not checked yet */
    PORT_UPD_CHECKING,
    PORT_UPD_UPTODATE,
    PORT_UPD_AVAILABLE,         /* latest[] is newer (a dev build: any release) */
    PORT_UPD_CHECK_FAILED,      /* error[] says why */
    PORT_UPD_DOWNLOADING,       /* done / size */
    PORT_UPD_VERIFYING,
    PORT_UPD_EXTRACTING,        /* done / size: files */
    PORT_UPD_READY,             /* staged: restart to finish */
    PORT_UPD_FAILED,            /* the install failed; error[] says why */
    PORT_UPD_RESTARTING
};

typedef struct PortUpdateInfo
{
    int state;                  /* PORT_UPD_* */
    int dev;                    /* this build is not a release */
    int alpha;                  /* the channel: 1 = release candidates too */
    char current[48];           /* "v1.2.0", or "DEV 2187-20261207" */
    char latest[32];            /* the newest release on the channel, "" if none */
    int latestRc;               /* ...is a release candidate */
    char published[16];         /* its date, "2026-12-10" */
    char notes[1024];           /* its release notes (plain text, cut short) */
    long long size, done;       /* download bytes; extraction: files */
    char error[160];
} PortUpdateInfo;

/* the boot: clears what an earlier update left, then checks in the background */
void portUpdateStart(void);
/* check again now (the CHECK button, a channel change) */
void portUpdateCheck(void);
/* PORT_UPD_AVAILABLE -> download, verify, unpack, in the background */
void portUpdateInstall(void);
/* stop a download; the page goes back to AVAILABLE */
void portUpdateCancel(void);
/* PORT_UPD_READY: start GEMP-Updater.exe; 1 = it runs, the game must quit now */
int portUpdateLaunchSwap(void);
void portUpdateGet(PortUpdateInfo *out);

/* sim thread, every frame: the toasts (a new release; how the last update went) */
void portUpdateTick(void);

#ifdef __cplusplus
}
#endif

#endif
