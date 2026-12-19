// 时间胶囊·记事本·工作台 —— Java 后端（单文件源码启动：java 工程5胶囊Java.java）
// 端口 8093；存储 /tmp/胶囊工作台93.jsonl（JSON Lines：三行计数+逐条记录）；API 与明/Py 版同名
import com.sun.net.httpserver.HttpServer;
import com.sun.net.httpserver.HttpExchange;
import java.io.*;
import java.net.InetSocketAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.time.LocalDate;
import java.util.*;

public class 工程5胶囊Java {
    static final String 文件 = "/tmp/胶囊工作台93.jsonl";

    // ── 最小 JSON 序列化/反序列化（自家数据形状：扁平对象+字符串值，够用且诚实） ──
    static String esc(String s) {
        return s.replace("\\", "\\\\").replace("\"", "\\\"")
                .replace("\n", "\\n").replace("\r", "\\r");
    }
    static String obj(Map<String, String> m) {
        StringBuilder b = new StringBuilder("{");
        boolean 首 = true;
        for (var e : m.entrySet()) {
            if (!首) b.append(",");
            b.append("\"").append(esc(e.getKey())).append("\":\"").append(esc(String.valueOf(e.getValue()))).append("\"");
            首 = false;
        }
        return b.append("}").toString();
    }
    static Map<String, String> parse(String j) {
        Map<String, String> m = new LinkedHashMap<>();
        System.out.println("[parse入] len=" + j.length() + " 前80=" + j.substring(0, Math.min(80, j.length())));
        var 匹 = java.util.regex.Pattern.compile("\"([^\"]+)\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"").matcher(j);
        while (匹.find()) {
            String v = 匹.group(2);
            if (v == null) v = "";
            m.put(匹.group(1), v.replace("\\n", "\n").replace("\\r", "\r")
                    .replace("\\\"","\"").replace("\\\\", "\\"));
        }
        return m;
    }

// ── 存储层：JSONL（三行头=三列表长度，其后逐条记录；行首标签 笔/胶/任） ──
    record 库(List<Map<String, String>> 笔记, List<Map<String, String>> 胶囊, List<Map<String, String>> 任务) {}
    static synchronized 库 载库() throws IOException {
        List<Map<String, String>> 笔 = new ArrayList<>(), 胶 = new ArrayList<>(), 任 = new ArrayList<>();
        if (Files.exists(Path.of(文件))) {
            for (String 行 : Files.readAllLines(Path.of(文件), StandardCharsets.UTF_8)) {
                if (行.length() < 2) continue;
                Map<String, String> m = parse(行.substring(2));
                switch (行.charAt(0)) {
                    case '笔' -> 笔.add(m);
                    case '胶' -> 胶.add(m);
                    case '任' -> 任.add(m);
                }
            }
        }
        return new 库(笔, 胶, 任);
    }
    static synchronized void 存库(库 k) throws IOException {
        StringBuilder b = new StringBuilder();
        for (var m : k.笔记()) b.append("笔").append(obj(m)).append("\n");
        for (var m : k.胶囊()) b.append("胶").append(obj(m)).append("\n");
        for (var m : k.任务()) b.append("任").append(obj(m)).append("\n");
        Files.writeString(Path.of(文件), b.toString(), StandardCharsets.UTF_8);
    }
    static int 下一号(List<Map<String, String>> 列) {
        return 列.stream().mapToInt(m -> Integer.parseInt(m.get("id"))).max().orElse(0) + 1;
    }
    static String 今() { return LocalDate.now().toString(); }

    static String 读体(HttpExchange x) throws IOException {
        String 头长 = x.getRequestHeaders().getFirst("Content-length");
        int 长 = (头长 == null) ? 0 : Integer.parseInt(头长);
        byte[] b = x.getRequestBody().readNBytes(长);
        return new String(b, StandardCharsets.UTF_8);
    }

    static void 答(HttpExchange x, int 码, String 体) throws IOException {
        byte[] b = 体.getBytes(StandardCharsets.UTF_8);
        x.getResponseHeaders().set("Content-Type", "application/json; charset=utf-8");
        x.getResponseHeaders().set("Access-Control-Allow-Origin", "*");
        x.sendResponseHeaders(码, b.length);
        x.getResponseBody().write(b);
        x.close();
    }

    public static void main(String[] a) throws IOException {
        HttpServer 服 = HttpServer.create(new InetSocketAddress(8093), 0);
        服.createContext("/", x -> {
            try {
                String 方法 = x.getRequestMethod(), 路 = x.getRequestURI().getPath();
                库 k = 载库();
                if (方法.equals("GET") && 路.equals("/api/notes")) { 答(x, 200, "[" + k.笔记().stream().map(工程5胶囊Java::obj).reduce((p, q) -> p + "," + q).orElse("") + "]"); return; }
                String 体 = 读体(x);
                if (方法.equals("POST") && 路.equals("/api/notes")) {
                    var 项 = parse(体);
                    var 记 = new LinkedHashMap<String, String>();
                    记.put("id", String.valueOf(下一号(k.笔记())));
                    记.put("标题", 项.get("标题")); 记.put("内容", 项.get("内容")); 记.put("时间", 今());
                    k.笔记().add(记); 存库(k); 答(x, 200, obj(记)); return;
                }
                if (方法.equals("DELETE") && 路.startsWith("/api/notes/")) {
                    int 号 = Integer.parseInt(路.substring("/api/notes/".length()));
                    k.笔记().removeIf(m -> Integer.parseInt(m.get("id")) == 号);
                    存库(k); 答(x, 200, "{\"好\":1}"); return;
                }
                if (方法.equals("GET") && 路.equals("/api/capsules")) {
                    StringBuilder b = new StringBuilder("[");
                    boolean 首 = true;
                    String 今d = 今();
                    for (var 每 : k.胶囊()) {
                        if (!首) b.append(",");
                        首 = false;
                        if (每.get("揭示日").compareTo(今d) > 0) {
                            var 蒙 = new LinkedHashMap<String, String>(每);
                            蒙.put("内容", "🔒 未到揭示日"); 蒙.put("锁", "1");
                            b.append(obj(蒙));
                        } else {
                            每.put("锁", "0");
                            b.append(obj(每));
                        }
                    }
                    答(x, 200, b.append("]").toString()); 存库(k); return;
                }
                if (方法.equals("POST") && 路.equals("/api/capsules")) {
                    体 = 读体(x);
                    var 项 = parse(体);
                    var 记 = new LinkedHashMap<String, String>();
                    记.put("id", String.valueOf(下一号(k.胶囊())));
                    记.put("标题", 项.get("标题")); 记.put("内容", 项.get("内容")); 记.put("揭示日", 项.get("揭示日"));
                    k.胶囊().add(记); 存库(k); 答(x, 200, obj(记)); return;
                }
                if (方法.equals("GET") && 路.equals("/api/tasks")) { 答(x, 200, "[" + k.任务().stream().map(工程5胶囊Java::obj).reduce((p, q) -> p + "," + q).orElse("") + "]"); return; }
                if (方法.equals("POST") && 路.equals("/api/tasks")) {
                    体 = 读体(x);
                    var 项 = parse(体);
                    if (项.containsKey("id")) {
                        for (var 每 : k.任务()) if (每.get("id").equals(项.get("id"))) 每.put("状态", 项.get("状态"));
                    } else {
                        var 记 = new LinkedHashMap<String, String>();
                        记.put("id", String.valueOf(下一号(k.任务())));
                        记.put("标题", 项.get("标题")); 记.put("状态", 项.get("状态"));
                        k.任务().add(记);
                    }
                    存库(k); 答(x, 200, "{\"好\":1}"); return;
                }
                答(x, 404, "{\"错\":\"没有这个路径\"}");
            } catch (Exception e) {
                e.printStackTrace();
                try { 答(x, 500, "{\"错\":\"" + esc(String.valueOf(e)) + "\"}"); } catch (IOException ignored) {}
            }
        });
        服.setExecutor(java.util.concurrent.Executors.newCachedThreadPool());
        服.start();
        System.out.println("Java 后端听 8093");
    }
}
