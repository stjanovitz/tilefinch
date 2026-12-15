const plot = document.querySelector("canvas").getContext("2d");
const readings = [];
const pause = document.querySelector("#pause");
const peak = document.querySelector("#peak");
let paused = false, maximum = -Infinity;
const nameButton = document.querySelector("#name");
const statusText = document.querySelector("#status");
function save() {
    tilefinch.invoke("save", {name:nameButton.textContent, paused}).then(
        () => statusText.textContent = "Simulated sensor",
        () => statusText.textContent = "Not saved");
}
tilefinch.on("back", () => TilefinchKeyboard.cancel());
nameButton.onclick = () => {
    TilefinchKeyboard.open(document.querySelector("#dashboard"), nameButton.textContent,
        label => {
            if (label && label.trim()) {
                nameButton.textContent = label.trim();
                save();
            }
            document.title = nameButton.textContent;
        }, 16);
};

tilefinch.on("sample", value => {
    if (paused) return;
    maximum = Math.max(maximum, value);
    document.querySelector("#value").textContent = value.toFixed(1);
    peak.textContent = maximum.toFixed(1);
    if (readings.length === 60) readings.shift();
    readings.push(value);
    plot.fillStyle = "#182f3a";
    plot.fillRect(0, 0, 480, 120);
    plot.fillStyle = "#75ebcc";
    readings.forEach((v, i) => {
        const height = Math.round((v - 19) * 20);
        plot.fillRect(480 - (readings.length - i) * 8, 120 - height, 6, height);
    });
    document.title = "Live " + value.toFixed(1);
});
pause.onclick = () => {
    paused = !paused;
    pause.textContent = paused ? "Resume" : "Pause";
    document.title = paused ? "Paused" : "Resuming";
    save();
};
document.querySelector("#reset").onclick = () => {
    maximum = -Infinity;
    peak.textContent = "--";
};
tilefinch.invoke("restore").then(state => {
    if (state && typeof state.name === "string" && state.name.trim() &&
        Array.from(state.name).length <= 16 && typeof state.paused === "boolean") {
        nameButton.textContent = state.name;
        paused = state.paused;
        pause.textContent = paused ? "Resume" : "Pause";
        document.title = paused ? "Paused" : state.name;
    }
}, () => statusText.textContent = "Restore failed").then(() => tilefinch.ready());
