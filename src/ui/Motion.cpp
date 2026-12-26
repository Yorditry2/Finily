#include "ui/Motion.h"

#include "ui/DesignTokens.h"

#include <QPixmap>
#include <QWidget>

namespace finily {

EntryEffect::EntryEffect(QWidget* widget)
    : QGraphicsEffect(widget) {
    setEnabled(false);
    widget->setGraphicsEffect(this);
}

void EntryEffect::setProgress(qreal progress) {
    m_progress = progress;
    setEnabled(progress < 1.0);
    update();
}

void EntryEffect::draw(QPainter* painter) {
    QPoint at;
    const QPixmap shot = sourcePixmap(Qt::LogicalCoordinates, &at, QGraphicsEffect::NoPad);
    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    tokens::motion::applyEntry(*painter, m_progress, sourceBoundingRect().center());
    painter->drawPixmap(at, shot);
    painter->restore();
}

void playEntry(QWidget* widget, std::function<void(qreal)> step) {
    auto* effect = static_cast<EntryEffect*>(widget->graphicsEffect());
    if (!effect)
        effect = new EntryEffect(widget);
    auto* anim = effect->findChild<QVariantAnimation*>();
    if (!anim) {
        anim = new QVariantAnimation(effect);
        QObject::connect(anim, &QVariantAnimation::valueChanged, effect, [effect, step](const QVariant& v) {
            effect->setProgress(v.toReal());
            if (step)
                step(v.toReal());
        });
    }
    tokens::motion::run(anim, 0.0, true);
}

namespace {

class ExitShot : public QWidget {
public:
    explicit ExitShot(QWidget* source)
        : QWidget(source->window()),
          m_shot(source->size() * source->devicePixelRatioF()) {
        // Sin grab(): rellena de gris lo que en la ventana es transparente, y al cerrar una ventana
        // que lo tapa todo la hoja desaparecía un instante detrás de la foto.
        m_shot.setDevicePixelRatio(source->devicePixelRatioF());
        m_shot.fill(Qt::transparent);
        source->render(&m_shot, {}, {}, QWidget::DrawChildren);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setGeometry(QRect(source->mapTo(source->window(), QPoint(0, 0)), source->size()));
        connect(&m_anim, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
        connect(&m_anim, &QVariantAnimation::finished, this, &QObject::deleteLater);
        show();
        raise();
        tokens::motion::run(&m_anim, 1.0, false);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setOpacity(m_anim.currentValue().toReal());
        p.drawPixmap(0, 0, m_shot);
    }

private:
    QPixmap m_shot;
    QVariantAnimation m_anim;
};

} // namespace

void playExit(QWidget* widget) {
    if (widget->isVisible())
        new ExitShot(widget);
}

} // namespace finily
