const el = id => document.getElementById(id);
let session, remaining = 0, busy = false;
async function request(path, method, body) {
    const response = await fetch(path, {method, headers: {"Content-Type":"application/json"}, body:JSON.stringify(body)});
    const data = await response.json();
    if (!response.ok) throw new Error(data.error || response.statusText);
    return data;
}
function show(page) {
    session = page.session;
    remaining = page.remaining;
    el("results").replaceChildren();
    for (const row of page.results) {
        const card = document.createElement("article");
        const handle = document.createElement("strong");
        handle.textContent = "@" + row.handle;
        const text = document.createElement("p");
        text.textContent = row.text;
        const link = document.createElement("a");
        if (/^https?:\/\//i.test(row.url)) link.href = row.url;
        link.textContent = "View post";
        const score = document.createElement("small");
        score.textContent = " · score " + row.score.toFixed(3);
        card.append(handle, text, link, score);
        el("results").append(card);
    }
    el("status").textContent = page.results.length + " shown · " + remaining + " remaining";
    el("metrics").textContent = JSON.stringify(page.measurement, null, 2);
}
async function run(action) {
    if (busy) return;
    busy = true;
    try { await action(); }
    catch (error) { el("status").textContent = error.message; }
    finally {
        busy = false;
        el("next").disabled = !session || !remaining;
        el("reset").disabled = !session;
    }
}
el("method").onchange = () => { el("weight").disabled = el("method").value !== "Hybrid"; };
el("search").onsubmit = event => {
    event.preventDefault();
    run(async () => {
        const method = el("method").value;
        const weight = method === "BM25" ? 0 : method === "Cosine" ? 1 : +el("weight").value;
        const prev = session;
        show(await request("/search","POST",{query:el("query").value,semantic_weight:weight,
            workers:+el("workers").value, k:+el("k").value, ranking:el("ranking").value}));
        if (prev) await request("/session","DELETE",{session:prev});
    });
};
el("next").onclick = () => run(async () => show(await request("/next","POST",{session})));
el("reset").onclick = () => run(async () => {
    await request("/session","DELETE",{session});
    session = undefined;
    remaining = 0;
    el("results").replaceChildren();
    el("metrics").textContent = "";
    el("status").textContent = "";
});
