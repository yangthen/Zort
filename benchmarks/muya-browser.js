import {Muya} from '@muyajs/core';
import '@muyajs/core/lib/core.css';

function markerRange(host) {
    const texts = document.createTreeWalker(host, NodeFilter.SHOW_TEXT);
    for (let node = texts.nextNode(); node; node = texts.nextNode()) {
        const index = node.nodeValue.indexOf('ZORT BENCH');
        if (index < 0) continue;
        const range = document.createRange();
        range.setStart(node, index);
        range.setEnd(node, index + 'ZORT BENCH'.length);
        return range;
    }
    return null;
}

window.runMuyaBenchmark = async (markdown) => {
    const placeholder = document.getElementById('editor');
    const t0 = performance.now();
    const editor = new Muya(placeholder, {markdown, footnote: false, codeBlockLineNumbers: false});
    const t1 = performance.now();
    await editor.init();
    const t2 = performance.now();
    let marker = markerRange(editor.domNode);
    if (!marker) {
        await new Promise(resolve => requestAnimationFrame(resolve));
        marker = markerRange(editor.domNode);
    }
    if (!marker) throw Error('Muya did not render the marker');
    const box = marker.getBoundingClientRect();
    if (box.width <= 0 || box.height <= 0 || box.top >= innerHeight || box.bottom <= 0) {
        throw Error('Marker not in the viewport');
    }
    const t3 = performance.now();
    await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    return {construct_ms: t1-t0, init_ms: t2-t1, first_heading_layout_ms: t3-t0,
        two_browser_frames_ms: performance.now()-t0};
};
