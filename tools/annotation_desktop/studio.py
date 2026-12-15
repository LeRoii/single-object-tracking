"""Vector controls for the annotation workspace."""
from .thumbnails import Thumbnails
from PySide6.QtGui import QIcon, QPixmap, QPainter, QColor
from PySide6.QtCore import QSize, Qt, Signal
from PySide6.QtWidgets import QPushButton, QLabel, QComboBox
from .replay import render, layers

ICONS = {
    "folder": "M2.5 6a2 2 0 0 1 2-2H9l2.5 3h8A2 2 0 0 1 21.5 9v9a2 2 0 0 1-2 2h-15a2 2 0 0 1-2-2Z M3 10h18",
    "max": "M4 9V4h5 M15 4h5v5 M20 15v5h-5 M9 20H4v-5",
    "target": "M4 8V4h4 M16 4h4v4 M20 16v4h-4 M8 20H4v-4 M9 9h6v6H9z",
    "share": "M12 15V3m-5 5 5-5 5 5M4 11v9h16v-9",
    "zoom": "M17 10.5a6.5 6.5 0 1 1-13 0 6.5 6.5 0 0 1 13 0M15 15l6 6 M7.5 10.5h6 M10.5 7.5v6",
    "select": "M4 3l16 9-7 1.5 4 6-3 1.5-4-6-4.5 5Z",
    "rect": "M7 5h10M7 19h10 M5 7v10M19 7v10 M3 3h4v4H3zM17 3h4v4h-4zM3 17h4v4H3zM17 17h4v4h-4z",
    "minus": "M5 12h14",
    "plus": "M5 12h14M12 5v14",
    "compare": "M9 4H3v16h6M15 4h6v16h-6M12 2v20",
    "undo": "M9 5l-6 6 6 6M3 11h11q7 0 7 8",
    "redo": "M15 5l6 6-6 6M21 11H10q-7 0-7 8",
    "fit": "M3 8V4h4m10 0h4v4m0 8v4h-4M7 20H3v-4M7 8h10v8H7z",
    "keyboard": "M2 5h20v14H2z M6 9h.1m4 0h.1m4 0h.1m4 0h.1 M6 12h.1m4 0h.1m4 0h.1m4 0h.1M8 15h8",
    "pin": "M12 2l5 5-5 5-5-5zM12 12v9",
    "video": "M3 5h18v14H3z M10 9l5 3-5 3z",
    "split": "M3 4h18v16H3z M15 4v16",
}


def icon(name, color="#384e69"):
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="48" height="48"><path d="{ICONS[name]}" fill="none" stroke="{color}" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"/></svg>'
    pix = QPixmap()
    pix.loadFromData(svg.encode(), "SVG")
    return QIcon(pix)


def tool(layout, name, hint, action):
    button = QPushButton()
    button.setIcon(icon(name))
    button.setIconSize(QSize(21,21))
    button.setFixedSize(36,36)
    button.setToolTip(hint)
    button.setAccessibleName(hint)
    button.clicked.connect(action)
    layout.addWidget(button)
    return button


def loupe(label, frame, row):
    if label.isVisible():
        preview = render(frame, layers(row), label.width()*2, label.height()*2, True)
        label.setPixmap(QPixmap.fromImage(preview).scaled(label.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation))


def film_image(frame):
    return render(frame, layers({}), 180, 102)


class Filmstrip(QLabel):
    selected = Signal(int)

    def __init__(self):
        super().__init__()
        self.thumbs = Thumbnails(self)
        self.images = []
        self.count = 0
        self.setFixedHeight(38)
        self.setCursor(Qt.PointingHandCursor)

    def load(self, info):
        self.images = []
        self.count = info["frame_count"]
        n = min(20,self.count)
        jobs = [(int((i+.5)*self.count/n),film_image) for i in range(n)]
        self.thumbs.start(info["path"], jobs, self.ready)

    def ready(self, images):
        self.images = images
        self.update()

    def paintEvent(self, event):
        painter = QPainter(self)
        painter.setPen(QColor("#44536a"))
        painter.drawText(4,24,"视频")
        for i,image in enumerate(self.images):
            if image is not None:
                span = (self.width()-98)/len(self.images)
                painter.drawImage(self.rect().adjusted(90+round(i*span),0,
                    89+round((i+1)*span)-self.width(),0),image)

    def mousePressEvent(self, event):
        if self.count and event.position().x() >= 90:
            self.selected.emit(int((event.position().x()-90)*self.count/(self.width()-98)))

class StatePicker(QComboBox):
    """Present localized labels while exposing the stored state to callers."""
    def currentText(self):
        return self.currentData() or ""

    def setCurrentText(self, state):
        index = self.findData(state)
        if index >= 0:
            self.setCurrentIndex(index)
