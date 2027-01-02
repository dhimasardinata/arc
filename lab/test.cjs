// Drives the built lab in a real browser through the workflows it promises.
// usage: node lab/test.cjs [screenshot-folder]   (needs playwright; build first)

const assert = require("node:assert/strict");
const { execFileSync, spawnSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { chromium } = require("playwright");

const root = path.join(__dirname, "..");
const page0 = `file://${root}/build/engine/arc-lab.html`;
const cli = path.join(root, "build/engine/arc-sim");
const golden = Object.fromEntries(
    fs.readFileSync(path.join(root, "engine/tests/golden.txt"), "utf8").trim().split("\n").map((l) => l.split(/\s+/).reverse()),
);
const shots = process.argv[2];
const scratch = fs.mkdtempSync(path.join(os.tmpdir(), "arc-lab-"));

let browser;
async function open(size = { width: 1440, height: 900 }, more = {}) {
    const context = await browser.newContext({ viewport: size, acceptDownloads: true, ...more });
    const page = await context.newPage();
    page.setDefaultTimeout(8000);
    page.faults = [];
    page.asked = [];
    page.on("pageerror", (e) => page.faults.push(e.stack));
    page.on("console", (m) => ["error", "warning"].includes(m.type()) && page.faults.push(m.text()));
    page.on("request", (r) => /^(file|blob|data):/.test(r.url()) || page.asked.push(r.url()));
    await page.goto(page0);
    await state(page, "Ready");
    return page;
}
const state = (page, want) => page.waitForFunction((w) => document.querySelector("#state").textContent === w, want, { timeout: 12000 });
// Two frames: every queued redraw has happened.
const settle = (page) => page.evaluate(() => new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done))));
const text = (page, selector) => page.locator(selector).first().textContent();
const digest = async (page) => (await text(page, "#digest")).replace("digest ", "");
async function run(page) {
    await page.click("#play");
    await state(page, "Finished");
    await page.waitForTimeout(60);
}
async function command(page, words) {
    await page.keyboard.press("Control+k");
    await page.fill("#palette-text", words);
    await page.keyboard.press("Enter");
}
async function save(page, words) {
    const [file] = await Promise.all([page.waitForEvent("download"), command(page, words)]);
    const to = path.join(scratch, file.suggestedFilename());
    await file.saveAs(to);
    return to;
}
const source = (page) => page.inputValue("#code");
async function write(page, body) {
    await page.click("#tab-code");
    await page.fill("#code", body);
    await page.waitForTimeout(450);
}

const tests = {
    async "every example matches the native digest"() {
        const page = await open();
        const names = { "Intelligent greenhouse": "greenhouse", "Closed-loop motor control": "motor", "PCBA production test": "pcba", "Distributed IoT network": "iot", "Server rack thermal management": "rack" };
        for (const [title, name] of Object.entries(names)) {
            await page.click(`#projects button:text-is("${title}")`);
            await state(page, "Ready");
            await run(page);
            assert.equal(await digest(page), golden[`${name}.arc`], name);
            if (shots) {
                await page.screenshot({ path: `${shots}/${name}.png` });
            }
        }
        return page;
    },
    async "change, fail, rewind, branch, export, replay natively"() {
        const page = await open();
        // A change before the start rewrites the text.
        await page.fill("#param-target", "27");
        await page.keyboard.press("Tab");
        await page.waitForFunction(() => document.querySelector("#code").value.includes("param target = 27 degC"));
        await state(page, "Ready");
        await run(page);
        const first = await digest(page);
        // Rewind and run again: same result.
        await page.fill("#timeline", "4000");
        await state(page, "Paused");
        await page.click("#play");
        await state(page, "Finished");
        assert.equal(await digest(page), first, "rewinding does not change the run");
        // Rewind and inject a failure: a new timeline.
        await page.fill("#timeline", "3000");
        await state(page, "Paused");
        await page.locator(".fault-row", { hasText: "fan.jammed" }).locator("button").click();
        await page.waitForFunction(() => S.changes.length === 1);
        await page.click("#play");
        await state(page, "Finished");
        const branch = await digest(page);
        assert.notEqual(branch, first);
        await page.click("#tab-runs");
        assert.equal(await page.locator("#runs tbody tr").count(), 2);
        // The first run is kept whole and can be laid over the second.
        await page.locator("#runs input[type=checkbox]").first().check();
        assert.deepEqual(await page.evaluate(() => S.runs.map((r) => r.trace.n)), [865, 865]);
        // Going back before the change and on again replays it.
        await page.fill("#timeline", "1000");
        await state(page, "Paused");
        await page.click("#play");
        await state(page, "Finished");
        assert.equal(await digest(page), branch, "the change is replayed");
        const file = await save(page, "export replay");
        const out = execFileSync(cli, ["replay", file], { encoding: "utf8" });
        assert.match(out, /replay digest matches/);
        const csv = fs.readFileSync(await save(page, "export trace"), "utf8").trim().split("\n");
        assert.equal(csv.length, 866);
        const report = JSON.parse(fs.readFileSync(await save(page, "export report"), "utf8"));
        assert.equal(report.digest, branch);
        if (shots) {
            await page.click("#tab-runs");
            await page.screenshot({ path: `${shots}/runs.png` });
            await page.click("#tab-scope");
            await page.hover("#scope", { position: { x: 600, y: 80 } });
            await page.waitForTimeout(80);
            await page.screenshot({ path: `${shots}/compare.png` });
        }
        return page;
    },
    async "edit on the canvas, undo and redo"() {
        const page = await open();
        await page.click('#projects button:text-is("Closed-loop motor control")');
        await page.waitForFunction(() => document.querySelector("#code").value.includes("DC motor"));
        await state(page, "Ready");
        const before = await source(page);
        await page.click("#side-library");
        const part = page.locator("#library .part", { hasText: "Sine" });
        await part.dragTo(page.locator("#diagram"), { targetPosition: { x: 320, y: 330 } });
        await page.waitForFunction(() => document.querySelector('.node[data-name="sine"]'));
        assert.match(await source(page), /use sine = Sine\(\)/);
        await page.waitForFunction(() => S.about.items.some((i) => i.name === "sine"));
        await settle(page);
        // Draw a wire from motor.speed to another input.
        await page.click("#zoom-fit");
        await settle(page);
        const out = page.locator('.node[data-name="motor"] [data-out="current"], .node[data-name="motor"] [data-out="speed"]').first();
        const to = page.locator('.node[data-name="pid"] [data-in="target"]');
        const [a, b] = [await out.boundingBox(), await to.boundingBox()];
        const name = await out.getAttribute("data-out");
        await page.mouse.move(a.x + a.width / 2, a.y + a.height / 2);
        await page.mouse.down();
        await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2, { steps: 5 });
        await page.mouse.up();
        await page.waitForFunction((n) => document.querySelector("#code").value.includes(`target = motor.${n}`), name);
        await page.keyboard.press("Control+z");
        await page.keyboard.press("Control+z");
        await page.waitForFunction((s) => document.querySelector("#code").value === s, before);
        await page.keyboard.press("Control+Shift+z");
        await page.waitForFunction(() => document.querySelector("#code").value.includes("use sine = Sine()"));
        // Keyboard only: move and delete a node.
        await state(page, "Ready");
        await page.locator('.node[data-name="sine"]').focus();
        await page.keyboard.press("ArrowRight");
        await page.keyboard.press("Delete");
        await page.waitForFunction(() => !document.querySelector("#code").value.includes("use sine"));
        return page;
    },
    async "errors, search and hostile input"() {
        const page = await open();
        const good = await source(page);
        await write(page, good.replace("param band = 1.5 K", "param band = 1.5 kg"));
        await state(page, "Does not compile");
        assert.match(await text(page, "#fault"), /Line \d+/);
        assert.equal(await page.locator("#play").isDisabled(), true);
        await write(page, good);
        await state(page, "Ready");
        // Text from a scenario must stay text.
        await write(page, 'scenario "<img src=x onerror=alert(1)>"\nrun 10 s\nstate x = 1 rate -x / 2 s\nat 1 s { log "<script>window.hacked = 1</script>" }\nmeasure low = min(x)\nexpect low > 5 "<b>bold</b>"\n');
        await state(page, "Ready");
        await run(page);
        assert.equal(await page.locator("#results b b, img, #event-list script").count(), 0);
        assert.match(await text(page, "#results"), /<b>bold<\/b>/);
        assert.match(await text(page, "#results"), /missed/);
        // A scenario that never ends can be paused and replaced.
        await write(page, "run 100000 s\npart P { var x = 0\nevery 1 us { x += 1 } }\nuse p[100] = P()\n");
        await state(page, "Ready");
        await page.click("#play");
        await page.waitForTimeout(300);
        await page.click("#play");
        await state(page, "Paused");
        return page;
    },
    async "events, causes, table, network, sweep and profile"() {
        const page = await open();
        await page.click("#tab-events");
        await page.check("#trace-all");
        await run(page);
        await page.fill("#event-search", "heat alarm");
        await page.locator("#event-list .event").last().click();
        assert.ok((await page.locator("#causes li").count()) >= 2, "an alarm has a cause");
        assert.match(await text(page, "#causes"), /crop heat alarm/);
        if (shots) {
            await page.screenshot({ path: `${shots}/events.png` });
        }
        await page.click("#tab-table");
        await settle(page);
        assert.ok((await page.locator("#table-rows .tr").count()) < 60, "only visible rows exist");
        await page.click("#tab-network");
        await settle(page);
        assert.match(await text(page, "#network"), /control\.radio/);
        await page.click("#tab-profile");
        await settle(page);
        assert.match(await text(page, "#profile"), /control\.every/);
        if (shots) {
            await page.screenshot({ path: `${shots}/profile.png` });
        }
        await page.click("#tab-sweep");
        await page.fill("#sweep-points", "5");
        await page.fill("#sweep-seeds", "3");
        await page.click("#sweep-go");
        await page.waitForFunction(() => /15 runs in/.test(document.querySelector("#sweep-state").textContent), null, { timeout: 30000 });
        assert.equal(await page.locator("#sweep-chart .point").count(), 5);
        const csv = fs.readFileSync(await save(page, "export sweep"), "utf8").trim().split("\n");
        assert.equal(csv.length, 16);
        // The browser sweep equals the native one, run for run.
        const native = execFileSync(cli, ["sweep", "scenarios/greenhouse.arc", "--vary", "target=15 degC..32 degC/5", "--seeds", "3"], { cwd: root, encoding: "utf8", stdio: ["ignore", "pipe", "ignore"] });
        const digests = (list) => list.join("\n").match(/\b[0-9a-f]{16}\b/g).toSorted();
        assert.deepEqual(digests(csv), digests(native.split("\n")));
        if (shots) {
            await page.screenshot({ path: `${shots}/sweep.png` });
        }
        return page;
    },
    async "projects survive a reload; files open"() {
        const page = await open();
        await page.click("#projects button:text-is('New')");
        await page.waitForFunction(() => document.querySelector("#title").value === "Untitled");
        await state(page, "Ready");
        await page.fill("#title", "Bench <1>");
        await page.keyboard.press("Tab");
        await page.waitForTimeout(100);
        await page.reload();
        await state(page, "Ready");
        assert.equal(await page.inputValue("#title"), "Bench <1>");
        await page.setInputFiles("#file", path.join(root, "scenarios/motor.arc"));
        await page.waitForFunction(() => document.querySelector("#code").value.includes("DC motor"));
        await state(page, "Ready");
        await run(page);
        assert.equal(await digest(page), golden["motor.arc"]);
        return page;
    },
    async "every library part compiles and runs"() {
        const page = await open();
        const ids = await page.evaluate(() => library.map((p) => p.id));
        for (const id of ids) {
            await page.evaluate((part) => edit(`run 20 s\n`, "test") || addPart(part), id);
            await page.waitForTimeout(40);
            await page.waitForFunction(() => S.key && S.about?.items.length === 1 && S.source.includes("use"), null, { timeout: 5000 });
            assert.equal(await page.evaluate(() => S.fault?.message ?? ""), "", id);
            await run(page);
        }
        return page;
    },
    async "long scenarios can be edited by mouse and keyboard"() {
        const page = await open();
        await page.click("#tab-code");
        const line = (n) => page.evaluate((i) => document.querySelector("#code").value.split("\n")[i - 1], n);
        const visible = () => page.evaluate(() => {
            const text = document.querySelector("#code");
            const at = text.value.slice(0, text.selectionStart).split("\n").length;
            const top = document.querySelector("#editor").scrollTop;
            return { at, seen: (at - 1) * 19 + 8 >= top && at * 19 + 8 <= top + document.querySelector("#editor").clientHeight };
        });
        await page.click("#code", { position: { x: 200, y: 20 } });
        for (let i = 0; i < 60; i += 1) {
            await page.keyboard.press("ArrowDown");
        }
        await settle(page);
        await settle(page);
        const caret = await visible();
        assert.ok(caret.at > 55 && caret.seen, `the caret stays in view: ${JSON.stringify(caret)}`);
        await page.evaluate(() => (document.querySelector("#editor").scrollTop = 0));
        await page.hover("#editor");
        await page.mouse.wheel(0, 1000);
        await page.waitForFunction(() => document.querySelector("#editor").scrollTop > 900);
        const box = await page.locator("#editor").boundingBox();
        const top = await page.evaluate(() => document.querySelector("#editor").scrollTop);
        const want = Math.floor((top + 200 - 8) / 19) + 1;
        await page.mouse.click(box.x + 700, box.y + 200);
        await page.keyboard.type(" # here");
        assert.match(await line(want), /# here$/, "typing lands on the clicked line");
        await write(page, `${"# filler\n".repeat(80)}let x = nope\n`);
        await state(page, "Does not compile");
        await page.click("#fault button");
        await settle(page);
        await settle(page);
        assert.deepEqual(await visible(), { at: 81, seen: true });
        shots && (await page.screenshot({ path: `${shots}/code.png` }));
        const huge = path.join(scratch, "huge.arc");
        fs.writeFileSync(huge, "# x\n".repeat(200000));
        await page.setInputFiles("#file", huge);
        await page.waitForFunction(() => document.querySelector("#numbers").textContent.endsWith("200001"));
        return page;
    },
    async "any run length finishes, and stop ends a run"() {
        const page = await open();
        for (const length of ["1 us", "100.1 ms", "0.1234567 s", "3.3333333 s", "100 ns", "4000 day"]) {
            await write(page, `run ${length}\nstate x = 1 rate -x / 1 s\nmeasure m = final(x)\n`);
            await state(page, "Ready");
            await run(page);
        }
        await write(page, "run 10 s\nstate x = 0 rate 1 / 1 s\nwhen x > 3 { stop }\nmeasure m = final(x)\nexpect x < 5\n");
        await state(page, "Ready");
        await run(page);
        assert.match(await text(page, "#results"), /held/);
        assert.match(await digest(page), /^[0-9a-f]{16}$/);
        await write(page, 'run 10 s\nvar x = 0\nat 2 s { require x > 1 "x was set" }\n');
        await state(page, "Ready");
        await page.click("#play");
        await state(page, "Failed");
        await page.waitForTimeout(5300);
        assert.match(await text(page, "#results"), /x was set/, "the reason stays");
        return page;
    },
    async "edits never touch text that does not compile"() {
        const page = await open();
        const good = await source(page);
        const broken = `# a comment\n${good}\nlet z = nope\n`;
        await write(page, broken);
        await state(page, "Does not compile");
        await page.click("#tab-system");
        await page.fill("#param-target", "27");
        await page.keyboard.press("Tab");
        await page.locator('.node[data-name="weather"]').focus();
        await page.keyboard.press("Delete");
        await page.waitForTimeout(300);
        assert.equal(await source(page), broken);
        // A project that never compiled shows nothing of the one before it.
        await write(page, good);
        await state(page, "Ready");
        await run(page);
        const file = path.join(scratch, "broken.arc");
        fs.writeFileSync(file, 'scenario "Broken"\nlet a = nope\n');
        await page.setInputFiles("#file", file);
        await state(page, "Does not compile");
        await settle(page);
        assert.equal(await page.locator(".node, .measure, .param").count(), 0);
        assert.equal(await text(page, "#digest"), "");
        return page;
    },
    async "keyboard focus, held keys and ranges"() {
        const page = await open();
        await page.locator('input[type=range][aria-label="target"]').focus();
        for (let i = 0; i < 5; i += 1) {
            await page.keyboard.press("ArrowRight");
        }
        await page.waitForFunction(() => !S.waiting && S.source === S.compiled);
        await settle(page);
        assert.equal(await page.evaluate(() => document.activeElement.getAttribute("aria-label")), "target");
        const moved = Number(/param target = (\S+) degC/.exec(await source(page))[1]);
        assert.ok(moved > 25.4 && moved < 25.5, `five presses make five steps: ${moved}`);
        await page.fill("#param-target", "500");
        await page.keyboard.press("Tab");
        assert.match(await text(page, "#toast"), /between 15 and 32/);
        const fault = page.locator(".fault-row", { hasText: "fan.jammed" }).locator("button");
        await fault.focus();
        await page.keyboard.press("Enter");
        await page.waitForFunction(() => S.changes.length === 1);
        await settle(page);
        assert.match(await page.evaluate(() => document.activeElement.getAttribute("aria-label")), /fan\.jammed/);
        // Alt+Left rewinds from the scope as well; A sets a cursor.
        await page.locator("#scope").focus();
        await page.keyboard.press("Shift+A");
        assert.equal(await page.evaluate(() => S.cursors.length), 1);
        await page.keyboard.press("ArrowRight");
        assert.match(await text(page, "#spoken"), /degC/);
        await page.keyboard.press("Control+k");
        assert.equal(await page.locator('#palette-list [aria-selected="true"]').count(), 1);
        return page;
    },
    async "runs carry their seed, values and changes"() {
        const page = await open();
        await run(page);
        await page.click("#restart");
        await page.waitForFunction(() => S.now === 0);
        await page.fill("#param-target", "27");
        await page.keyboard.press("Tab");
        await page.waitForFunction(() => S.source === S.compiled && S.source.includes("target = 27"));
        await state(page, "Ready");
        await run(page);
        await page.click("#tab-runs");
        assert.equal(await page.locator("#runs tbody tr").count(), 2, "the example's run is kept for comparison");
        // A native run with its own values, seed and change opens and repeats here.
        const made = path.join(scratch, "native.arcrun");
        // Status 1 only says that an expectation was missed, as it should be here.
        const native = spawnSync(cli, ["run", "scenarios/greenhouse.arc", "--set", "target=28 degC", "--seed", "7", "--poke", "6 h:fan.jammed=1", "--manifest", made], { cwd: root });
        assert.ok(native.status <= 1);
        const want = /digest (\w+)/.exec(fs.readFileSync(made, "utf8"))[1];
        await page.setInputFiles("#file", made);
        await page.waitForFunction(() => S.seed === 7 && S.changes.length === 1);
        await state(page, "Ready");
        await run(page);
        assert.equal(await digest(page), want);
        await page.reload();
        await state(page, "Ready");
        await run(page);
        assert.equal(await digest(page), want, "it survives a reload");
        await page.click("#restart");
        await page.waitForFunction(() => S.now === 0);
        await page.fill("#param-target", "20");
        await page.keyboard.press("Tab");
        await page.waitForFunction(() => S.source === S.compiled && S.source.includes("target = 20 degC"));
        assert.equal(await page.inputValue("#param-target"), "20");
        // Parts added one after another do not hide each other.
        await page.click("#side-library");
        for (const id of ["Lag", "Spring"]) {
            await page.locator("#library .part", { hasText: id }).first().click();
            await page.waitForFunction((n) => S.source === S.compiled && diagram.nodes.has(n), id.toLowerCase());
        }
        const [a, b] = await page.evaluate(() => ["lag", "spring"].map((n) => diagram.nodes.get(n)).map(({ x, y }) => ({ x, y })));
        assert.ok(Math.abs(a.x - b.x) >= 176 || Math.abs(a.y - b.y) >= 90, JSON.stringify([a, b]));
        // Stopping a sweep while its workers start stops it.
        await page.click("#tab-sweep");
        await page.dblclick("#sweep-go");
        await page.waitForTimeout(1200);
        const first = await page.evaluate(() => sweep.results.length);
        await page.waitForTimeout(400);
        assert.equal(await page.evaluate(() => sweep.results.length), first);
        return page;
    },
    async "small, dark and touch screens"() {
        const page = await open({ width: 390, height: 780 }, { colorScheme: "dark", hasTouch: true, isMobile: true });
        await run(page);
        for (const pane of ["side", "main", "bottom", "right"]) {
            await page.tap(`#pane-nav [data-pane=${pane}]`);
            await page.waitForTimeout(80);
            const wide = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth);
            assert.equal(wide, false, `${pane} fits the width`);
            if (shots) {
                await page.screenshot({ path: `${shots}/phone-${pane}.png` });
            }
        }
        const big = await open({ width: 1920, height: 1080 }, { colorScheme: "dark" });
        await big.click('#projects button:text-is("PCBA production test")');
        await state(big, "Ready");
        await run(big);
        shots && (await big.screenshot({ path: `${shots}/dark.png` }));
        page.faults.push(...big.faults);
        const middle = await open({ width: 1024, height: 700 });
        await run(middle);
        shots && (await middle.screenshot({ path: `${shots}/tablet.png` }));
        page.faults.push(...middle.faults);
        return page;
    },
    async "controls have names"() {
        const page = await open();
        const nameless = await page.evaluate(() =>
            [...document.querySelectorAll("button,input,select,textarea,[role=separator]")]
                .filter((e) => e.type !== "file")
                .filter((e) => !(e.getAttribute("aria-label") || e.textContent.trim() || e.labels?.length || e.title))
                .map((e) => e.outerHTML.slice(0, 100)),
        );
        assert.deepEqual(nameless, []);
        return page;
    },
};

(async () => {
    browser = await chromium.launch();
    let bad = 0;
    const queue = Object.entries(tests);
    // Each test has its own browser context; three at a time.
    await Promise.all(
        [1, 2, 3].map(async () => {
            for (let next = queue.shift(); next; next = queue.shift()) {
                const [name, body] = next;
                const begin = Date.now();
                try {
                    const page = await body();
                    assert.deepEqual(page.faults, [], "no page errors");
                    assert.deepEqual(page.asked, [], "no network requests");
                    console.log(`ok    ${name}  ${((Date.now() - begin) / 1000).toFixed(1)} s`);
                } catch (error) {
                    bad += 1;
                    console.log(`FAIL  ${name}\n${error.stack}`);
                }
            }
        }),
    );
    await browser.close();
    fs.rmSync(scratch, { recursive: true });
    process.exit(bad ? 1 : 0);
})();
