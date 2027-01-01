// Start the static build before running this optional Playwright suite.
const { chromium } = require('playwright')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const { execFileSync } = require('node:child_process')
async function test() {
    const browser = await chromium.launch({ executablePath: process.env.CHROMIUM })
    try {
        const page = await browser.newPage()
        const errors = []
        page.on('pageerror', (error) => {
            errors.push(error.message)
            console.error(error)
        })
        page.on('console', (m) => {
            if (m.type() === 'error') console.error(m.text())
        })
        await page.goto('http://127.0.0.1:3000/')
        page.setDefaultTimeout(5000)
        await page.waitForSelector('#state:text("Paused")')
        const click = (id) => page.locator('#' + id).click()
        for (const [width, height] of [
            [1440, 900],
            [1024, 768],
            [390, 844],
            [360, 740],
        ]) {
            await page.setViewportSize({ width, height })
            await page.waitForTimeout(200)
            await page.screenshot({ path: 'build/view-' + width + '.png', fullPage: true })
            assert.equal(await page.evaluate(() => document.body.scrollWidth), width)
        }
        await click('fault')
        await click('run')
        await page.waitForSelector('#m6:text("Fault")')
        await page.setViewportSize({ width: 1280, height: 800 })
        async function download(type) {
            await click('export')
            const [file] = await Promise.all([
                page.waitForEvent('download'),
                page.click('[data-file="' + type + '"]'),
            ])
            return fs.readFileSync(await file.path(), 'utf8')
        }
        const scenario = 'scenarios/outage.arc'
        assert.equal(await download('arc'), fs.readFileSync(scenario, 'utf8'))
        for (const type of ['csv', 'trace']) {
            const args = type === 'csv' ? [scenario] : ['--trace', scenario]
            assert.equal(
                await download(type),
                execFileSync('build/arc-lab', args, { encoding: 'utf8' }),
            )
        }
        await click('events')
        await page.waitForSelector('td:text("Fan outage")')
        await click('prev')
        await page.waitForSelector('#time:text("11:59")')
        await page.waitForSelector('#m6:text("On")')
        await click('next')
        await page.waitForSelector('#m6:text("Fault")')
        await click('first')
        await page.waitForSelector('#time:text("00:00")')
        await click('signals')
        await click('play')
        await page.waitForFunction(() => document.querySelector('#seek').value > 1)
        await click('play')
        await page.waitForSelector('#state:text("Paused")')
        await click('compare')
        await page.fill('#outage_min', '')
        await click('fault')
        await page.fill('#target_c', '27')
        await click('run')
        await page.waitForSelector('td:text("38.462")')
        await page.waitForFunction(() => document.querySelector('#state').textContent === 'Paused')
        const comparison = JSON.parse(await download('json'))
        assert.ok(comparison.pinned.source.includes('outage_min=120'))
        assert.ok(comparison.current.source.includes('target_c=27'))
        assert.ok(comparison.current.source.includes('outage_min=0'))
        await click('code')
        await page.fill('#source', 'bad')
        await click('run')
        await page.waitForSelector('#message:text("line 1")')
        await click('undo')
        await click('parameters')
        await click('theme')
        await page.reload()
        await page.waitForSelector('#state:text("Paused")')
        assert.equal(await page.inputValue('#target_c'), '27')
        await page.screenshot({ path: 'build/light.png' })
        await page.setInputFiles('#file', scenario)
        await page.waitForSelector('#m6:text("Fault")')
        assert.deepEqual(errors, [])
        console.log('browser workflows OK')
    } finally {
        await browser.close()
    }
}
test().catch((e) => {
    console.error(e)
    process.exitCode = 1
})
