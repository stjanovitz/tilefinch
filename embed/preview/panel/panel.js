async function refresh() {
    const data = await (await fetch("./data.json")).json();
    document.querySelector("strong").textContent = data.temperature.toFixed(1);
    document.querySelector("#humidity").textContent = data.humidity + "%";
    document.title = "Station ready";
    console.info("Loaded local readings");
    window.tilefinch?.ready?.();
}
refresh().catch(error => {
    console.error(String(error));
    window.tilefinch?.fail?.();
});
