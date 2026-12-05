import React, { useEffect, useRef, useState } from 'react';
import { createPortal } from 'react-dom';

interface DetachedPanelPortalProps {
  panelId: string;
  title: string;
  roleTag: string;
  onRedock: () => void;
  children: React.ReactNode;
}

function syncStylesToWindow(sourceDoc: Document, targetDoc: Document) {
  targetDoc.head.innerHTML = '';
  const styleNodes = sourceDoc.querySelectorAll('style, link[rel="stylesheet"]');
  styleNodes.forEach((node) => {
    targetDoc.head.appendChild(node.cloneNode(true));
  });
}

export const DetachedPanelPortal: React.FC<DetachedPanelPortalProps> = ({
  panelId,
  title,
  roleTag,
  onRedock,
  children,
}) => {
  const [mountNode, setMountNode] = useState<HTMLElement | null>(null);
  const [fallbackFloating, setFallbackFloating] = useState<boolean>(false);
  const [floatPos, setFloatPos] = useState<{ x: number; y: number }>({ x: 96, y: 74 });
  const dragOffsetRef = useRef<{ dx: number; dy: number } | null>(null);
  const childWinRef = useRef<Window | null>(null);
  const onRedockRef = useRef(onRedock);
  onRedockRef.current = onRedock;

  useEffect(() => {
    const features = 'width=840,height=620,left=120,top=90,resizable=yes,scrollbars=yes';
    const win = window.open('', `sheriff_gcs_${panelId}`, features);

    if (!win || win.closed) {
      setFallbackFloating(true);
      return;
    }

    childWinRef.current = win;
    win.document.title = `${title} — SHERIFF GCS`;
    syncStylesToWindow(document, win.document);

    win.document.body.innerHTML = '';
    win.document.body.style.margin = '0';
    win.document.body.style.padding = '8px';
    win.document.body.style.backgroundColor = '#070c17';
    win.document.body.style.backgroundImage =
      'radial-gradient(circle at 18% 15%, rgba(37, 99, 235, 0.24) 0%, transparent 45%), linear-gradient(145deg, #070c17 0%, #0b1426 55%, #060a14 100%)';
    win.document.body.style.color = '#eef2ff';
    win.document.body.style.height = '100vh';
    win.document.body.style.boxSizing = 'border-box';
    win.document.body.style.display = 'flex';
    win.document.body.style.flexDirection = 'column';
    win.document.body.style.overflow = 'hidden';

    const host = win.document.createElement('div');
    host.style.flex = '1';
    host.style.display = 'flex';
    host.style.flexDirection = 'column';
    host.style.minHeight = '0';
    win.document.body.appendChild(host);
    setMountNode(host);

    let cleaned = false;
    const handleExternalClose = () => {
      if (cleaned) return;
      cleaned = true;
      onRedockRef.current();
    };

    win.addEventListener('beforeunload', handleExternalClose);
    const pollClosed = window.setInterval(() => {
      if (win.closed) {
        window.clearInterval(pollClosed);
        handleExternalClose();
      }
    }, 300);

    const handleMainUnload = () => {
      if (!win.closed) {
        win.close();
      }
    };
    window.addEventListener('beforeunload', handleMainUnload);

    return () => {
      cleaned = true;
      window.clearInterval(pollClosed);
      window.removeEventListener('beforeunload', handleMainUnload);
      win.removeEventListener('beforeunload', handleExternalClose);
      if (!win.closed) {
        win.close();
      }
      childWinRef.current = null;
    };
  }, [panelId, title]);

  useEffect(() => {
    if (!fallbackFloating) return;

    const onMove = (e: PointerEvent) => {
      if (!dragOffsetRef.current) return;
      setFloatPos({
        x: Math.max(8, Math.min(window.innerWidth - 340, e.clientX - dragOffsetRef.current.dx)),
        y: Math.max(8, Math.min(window.innerHeight - 200, e.clientY - dragOffsetRef.current.dy)),
      });
    };

    const onUp = () => {
      dragOffsetRef.current = null;
    };

    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
    return () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
  }, [fallbackFloating]);

  if (fallbackFloating) {
    return (
      <div
        className="mc-floating-window"
        style={{ left: `${floatPos.x}px`, top: `${floatPos.y}px` }}
      >
        <div
          className="mc-window-chrome"
          style={{ cursor: 'grab' }}
          onPointerDown={(e) => {
            dragOffsetRef.current = {
              dx: e.clientX - floatPos.x,
              dy: e.clientY - floatPos.y,
            };
          }}
        >
          <div className="mc-window-title">
            <span className="mc-focus-bar role-spatial" />
            <span className="mc-window-title-text">{title}</span>
            <span className="mc-window-role-tag">{roleTag} · FLOATING</span>
          </div>
          <div className="mc-window-actions">
            <button
              type="button"
              className="mc-redock-btn"
              onClick={onRedock}
              title="Ana ekrana geri tuttur"
            >
              ↙ Ana Ekrana Tuttur
            </button>
          </div>
        </div>
        <div className="mc-window-content">{children}</div>
      </div>
    );
  }

  if (!mountNode) return null;

  return createPortal(
    <div className="mc-window" style={{ borderColor: 'rgba(96, 165, 250, 0.65)' }}>
      <div className="mc-window-chrome">
        <div className="mc-window-title">
          <span className="mc-focus-bar role-spatial" />
          <span className="mc-window-title-text">{title}</span>
          <span className="mc-window-role-tag">{roleTag} · AYRI PENCERE</span>
        </div>
        <div className="mc-window-actions">
          <button
            type="button"
            className="mc-redock-btn"
            onClick={() => {
              if (childWinRef.current && !childWinRef.current.closed) {
                childWinRef.current.close();
              }
              onRedock();
            }}
            title="Ayrı pencereyi kapat ve ana ekrana geri tuttur"
          >
            ↙ Ana Ekrana Tuttur
          </button>
        </div>
      </div>
      <div className="mc-window-content">{children}</div>
    </div>,
    mountNode
  );
};