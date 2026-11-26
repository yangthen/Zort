import {chromium} from 'playwright-core';
import {createHash} from 'node:crypto';
import {readFileSync, existsSync, appendFileSync, writeFileSync} from 'node:fs';
import {resolve, basename} from 'node:path';

const [executablePath, out, ...files] = process.argv.slice(2);
const pkg = JSON.parse(readFileSync('node_modules/@muyajs/core/package.json', 'utf8'));
const browser = await chromium.launch({executablePath, chromiumSandbox: true, headless: true, timeout: 12000});
try {
    writeFileSync(out, 'core,chrome,case,trial,bytes,sha256,status,construct_ms,init_ms,first_heading_layout_ms,two_browser_frames_ms\n');
    for (const path of files) {
        const source = readFileSync(path);
        const sha = createHash('sha256').update(source).digest('hex');
        const text = source.toString('utf8');
        for (let trial = 1; trial <= (source.length < 2 ** 21 ? 3 : 1); trial++) {
            const page = await browser.newPage({viewport: {width: 1050, height: 740}});
            const head = [pkg.version, browser.version(), basename(path, '.md'), trial, source.length, sha];
            let timer;
            try {
                await page.setContent('<main style="margin:32px;max-width:980px" id="editor"></main>');
                if (existsSync('bundle.css')) await page.addStyleTag({path: resolve('bundle.css')});
                await page.addScriptTag({path: resolve('bundle.js')});
                const metrics = await Promise.race([
                    page.evaluate(value => window.runMuyaBenchmark(value), text),
                    new Promise((_, reject) => {timer = setTimeout(() => reject(new Error('Time budget exhausted')), 20000);}),
                ]);
                const row = [...head, 'visible_heading', ...Object.values(metrics).map(ms => ms.toFixed(2))];
                appendFileSync(out, `${row.join(',')}\n`);
                console.log(row.join(','));
            } catch (err) {
                const status = err.message.startsWith('Time budget') ? 'deadline' : 'marker_unconfirmed';
                const row = [...head, status, '', '', '', ''];
                appendFileSync(out, `${row.join(',')}\n`);
                console.error(`${basename(path)}: ${err.message}`);
                if (source.length < 2 ** 21) break;
            } finally {
                clearTimeout(timer);
                await page.close();
            }
        }
    }
} finally {
    await browser.close();
}
