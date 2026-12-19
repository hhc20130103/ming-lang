// 明论坛 —— 多文件版逻辑（纯前端：fetch 三后端任一切换）
let 口 = 8091;
let 当前帖 = 0;

const api = async (路, 方法 = "GET", 体) => {
  const r = await fetch(`http://127.0.0.1:${口}${路}`, {
    method: 方法,
    headers: { "Content-Type": "application/json" },
    body: 体 ? JSON.stringify(体) : undefined
  });
  return r.json();
};

async function 刷列表() {
  const 帖 = await api("/api/posts");
  document.getElementById("帖子列表").innerHTML = 帖.map(p => `
    <div class="帖卡" onclick="开帖(${p.id})">
      <div class="头"><span>@${p.作者}</span><span>${p.时间}</span></div>
      <b>${p.标题}</b> <span class="徽">回帖 ${p.回帖数}</span>
      <div class="摘">${p.内容.length > 60 ? p.内容.slice(0, 60) + "…" : p.内容}</div>
    </div>`).join("") || "<p style='text-align:center;color:#889'>还没有帖子，发第一帖！</p>";
}

async function 开帖(id) {
  const { 帖, 回帖 } = await api("/api/posts/" + id);
  当前帖 = id;
  document.getElementById("帖标题").textContent = 帖.标题;
  document.getElementById("帖正文").innerHTML = `<small>@${帖.作者} · ${帖.时间}</small><br>${帖.内容}`;
  document.getElementById("回帖列表").innerHTML = 回帖.map(r => `
    <div class="回卡"><small>@${r.作者} · ${r.时间}</small><br>${r.内容}</div>`).join("") || "<p style='color:#889'>暂无回帖</p>";
  document.getElementById("帖对话").showModal();
}

document.getElementById("后端钮").onclick = e => {
  if (e.target.dataset.口) {
    口 = +e.target.dataset.口;
    document.querySelectorAll("#后端钮 button").forEach(b => b.classList.toggle("选中", b === e.target));
    刷列表();
  }
};

document.getElementById("发帖钮").onclick = async () => {
  const 作者 = document.getElementById("作者").value.trim();
  const 标题 = document.getElementById("标题").value.trim();
  const 内容 = document.getElementById("内容").value.trim();
  if (!作者 || !标题 || !内容) return alert("名字、标题、内容都要填");
  await api("/api/posts", "POST", { 作者, 标题, 内容 });
  document.getElementById("标题").value = "";
  document.getElementById("内容").value = "";
  刷列表();
};

document.getElementById("回帖钮").onclick = async () => {
  const 作者 = document.getElementById("回作者").value.trim();
  const 内容 = document.getElementById("回内容").value.trim();
  if (!作者 || !内容) return alert("名字和回帖内容都要填");
  await api(`/api/posts/${当前帖}/replies`, "POST", { 作者, 内容 });
  document.getElementById("回内容").value = "";
  开帖(当前帖);
  刷列表();
};

// id 与全局变量的绑定（作者框/标题框/内容框 按元素 id 自动成为全局——浏览器标准行为）
刷列表();
