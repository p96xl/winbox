"""Needs PySide6 6.8.3 for Windows, plus a.woff and a.ttf (any fonts) next to webfont.html on W: (as w.html)."""
import sys, os
from PySide6.QtCore import QUrl, QTimer
from PySide6.QtWidgets import QApplication
from PySide6.QtWebEngineWidgets import QWebEngineView
from PySide6.QtWebEngineCore import qWebEngineChromiumVersion
a = QApplication(sys.argv); v = QWebEngineView(); v.resize(330, 230); v.move(0, 0)
v.load(QUrl("file:///W:/w.html")); v.show()
def done():
    v.grab().save("W:\\%s.png" % sys.argv[1]); print("chromium", qWebEngineChromiumVersion(), flush=True); os._exit(0)
v.loadFinished.connect(lambda ok: QTimer.singleShot(4000, done)); QTimer.singleShot(25000, lambda: os._exit(3))
a.exec()
