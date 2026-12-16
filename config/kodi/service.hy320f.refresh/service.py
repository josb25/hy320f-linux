import json
import subprocess
import xbmc

REFRESH_BIN = "/usr/local/bin/hy320f-refresh"


def get_playing_fps():
    for info in ("Player.Process(VideoFPS)", "VideoPlayer.VideoFPS"):
        val = xbmc.getInfoLabel(info).replace(",", ".").strip()
        try:
            fps = float(val.split()[0])
            if 1.0 < fps <= 240.0:
                return fps
        except (IndexError, TypeError, ValueError):
            pass

    try:
        req = {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "XBMC.GetInfoLabels",
            "params": {"labels": ["Player.Process(VideoFPS)", "VideoPlayer.VideoFPS"]},
        }
        resp = json.loads(xbmc.executeJSONRPC(json.dumps(req)))
        res = resp.get("result", {})
        for key in ("Player.Process(VideoFPS)", "VideoPlayer.VideoFPS"):
            val = str(res.get(key, "")).replace(",", ".").strip()
            try:
                fps = float(val.split()[0])
                if 1.0 < fps <= 240.0:
                    return fps
            except (IndexError, TypeError, ValueError):
                pass
    except Exception:
        pass
    return None


class RefreshPlayer(xbmc.Player):
    def __init__(self):
        super().__init__()
        self._active = False
        self._last_fps = None

    def apply_current(self):
        if not self.isPlayingVideo():
            return
        fps = None
        for _ in range(15):
            fps = get_playing_fps()
            if fps is not None:
                break
            if not self.isPlayingVideo():
                return
            xbmc.sleep(100)
        if fps is None:
            return
        if not self._active or self._last_fps is None or abs(self._last_fps - fps) > 0.02:
            self._active = True
            self._last_fps = fps
            xbmc.log(f"service.hy320f.refresh: switching for fps={fps:.6f}", xbmc.LOGINFO)
            subprocess.Popen([REFRESH_BIN, "set", f"{fps:.6f}"])

    def onAVStarted(self):
        self.apply_current()

    def _reset(self):
        if self._active:
            self._active = False
            self._last_fps = None
            xbmc.log("service.hy320f.refresh: resetting to 60 Hz", xbmc.LOGINFO)
            subprocess.Popen([REFRESH_BIN, "reset"])

    def onPlayBackStopped(self):
        self._reset()

    def onPlayBackEnded(self):
        self._reset()

    def onPlayBackError(self):
        self._reset()


if __name__ == "__main__":
    xbmc.log("service.hy320f.refresh: starting", xbmc.LOGINFO)
    monitor = xbmc.Monitor()
    player = RefreshPlayer()
    if player.isPlayingVideo():
        player.apply_current()
    while not monitor.abortRequested():
        if player.isPlayingVideo():
            if not player._active:
                player.apply_current()
        elif player._active:
            player._reset()
        if monitor.waitForAbort(0.5):
            break
    player._reset()
