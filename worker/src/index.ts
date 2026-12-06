import { DurableObject } from "cloudflare:workers";

interface Session {
  id: string;
  name: string;
  joinedAt: number;
  queued: boolean;
  peerId: string | null;
  player: 0 | 1 | -1;
  host: boolean;
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const url = new URL(request.url);
    if (url.pathname === "/health") return Response.json({ ok: true, service: "uno-matchmaking" });
    if (url.pathname !== "/match") return new Response("Not found", { status: 404 });
    if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") {
      return new Response("Expected WebSocket upgrade", { status: 426 });
    }
    const room = env.MATCHMAKER.getByName("two-player-queue");
    return room.fetch(request);
  },
} satisfies ExportedHandler<Env>;

export class Matchmaker extends DurableObject<Env> {
  private sessions = new Map<WebSocket, Session>();

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    for (const ws of this.ctx.getWebSockets()) {
      const session = ws.deserializeAttachment() as Session | null;
      if (session?.id) this.sessions.set(ws, session);
    }
  }

  async fetch(request: Request): Promise<Response> {
    const pair = new WebSocketPair();
    const client = pair[0];
    const server = pair[1];
    const session: Session = {
      id: crypto.randomUUID(),
      name: "Player",
      joinedAt: Date.now(),
      queued: false,
      peerId: null,
      player: -1,
      host: false,
    };
    this.ctx.acceptWebSocket(server);
    server.serializeAttachment(session);
    this.sessions.set(server, session);
    return new Response(null, { status: 101, webSocket: client });
  }

  async webSocketMessage(ws: WebSocket, raw: string | ArrayBuffer): Promise<void> {
    const current = this.sessionFor(ws);
    if (!current) return;
    if (typeof raw !== "string" || raw.length > 32_000) {
      this.send(ws, { type: "error", message: "Message too large or invalid." });
      return;
    }

    let message: Record<string, unknown>;
    try {
      message = JSON.parse(raw) as Record<string, unknown>;
    } catch {
      this.send(ws, { type: "error", message: "Invalid JSON message." });
      return;
    }

    if (message.type === "join") {
      if (current.queued || current.peerId) return;
      current.name = this.cleanName(message.name);
      current.joinedAt = Date.now();
      const waiting = [...this.sessions.entries()]
        .filter(([other, session]) => other !== ws && session.queued && !session.peerId && other.readyState === WebSocket.OPEN)
        .sort((a, b) => a[1].joinedAt - b[1].joinedAt)[0];

      if (!waiting) {
        current.queued = true;
        this.save(ws, current);
        this.send(ws, { type: "queued" });
        return;
      }

      const [otherSocket, other] = waiting;
      current.queued = false;
      current.peerId = other.id;
      current.player = 1;
      current.host = false;
      other.queued = false;
      other.peerId = current.id;
      other.player = 0;
      other.host = true;
      this.save(ws, current);
      this.save(otherSocket, other);
      const [hostIceServers, guestIceServers] = await Promise.all([this.getIceServers(), this.getIceServers()]);
      this.send(otherSocket, { type: "matched", player: 0, host: true, opponent: current.name, iceServers: hostIceServers });
      this.send(ws, { type: "matched", player: 1, host: false, opponent: other.name, iceServers: guestIceServers });
      return;
    }

    if (message.type === "signal") {
      if (!current.peerId || !message.data || typeof message.data !== "object") return;
      const peer = this.socketById(current.peerId);
      if (peer) this.send(peer, { type: "signal", data: message.data });
      return;
    }

    if (message.type === "leave") this.detach(ws, current, true);
  }

  async webSocketClose(ws: WebSocket): Promise<void> {
    const session = this.sessionFor(ws);
    if (session) this.detach(ws, session, true);
    this.sessions.delete(ws);
  }

  async webSocketError(ws: WebSocket): Promise<void> {
    const session = this.sessionFor(ws);
    if (session) this.detach(ws, session, false);
    this.sessions.delete(ws);
  }

  private sessionFor(ws: WebSocket): Session | undefined {
    return this.sessions.get(ws) ?? (ws.deserializeAttachment() as Session | null) ?? undefined;
  }

  private save(ws: WebSocket, session: Session): void {
    this.sessions.set(ws, session);
    ws.serializeAttachment(session);
  }

  private socketById(id: string): WebSocket | undefined {
    for (const [ws, session] of this.sessions) {
      if (session.id === id && ws.readyState === WebSocket.OPEN) return ws;
    }
    for (const ws of this.ctx.getWebSockets()) {
      const session = ws.deserializeAttachment() as Session | null;
      if (session?.id === id && ws.readyState === WebSocket.OPEN) {
        this.sessions.set(ws, session);
        return ws;
      }
    }
    return undefined;
  }

  private detach(ws: WebSocket, session: Session, notifyPeer: boolean): void {
    session.queued = false;
    const peerSocket = session.peerId ? this.socketById(session.peerId) : undefined;
    session.peerId = null;
    session.player = -1;
    this.save(ws, session);
    if (peerSocket) {
      const peer = this.sessionFor(peerSocket);
      if (peer) {
        peer.peerId = null;
        peer.player = -1;
        peer.queued = false;
        this.save(peerSocket, peer);
      }
      if (notifyPeer) this.send(peerSocket, { type: "peer-left" });
    }
  }

  private async getIceServers(): Promise<unknown[]> {
    const keyId = this.env.TURN_KEY_ID;
    const token = this.env.TURN_KEY_API_TOKEN;
    if (!keyId || !token) return [{ urls: ["stun:stun.cloudflare.com:3478"] }];
    try {
      const response = await fetch(
        `https://rtc.live.cloudflare.com/v1/turn/keys/${encodeURIComponent(keyId)}/credentials/generate-ice-servers`,
        {
          method: "POST",
          headers: {
            Authorization: `Bearer ${token}`,
            "Content-Type": "application/json",
          },
          body: JSON.stringify({ ttl: 3600 }),
        },
      );
      if (!response.ok) return [{ urls: ["stun:stun.cloudflare.com:3478"] }];
      const data = (await response.json()) as { iceServers?: unknown[] };
      return Array.isArray(data.iceServers) ? data.iceServers : [{ urls: ["stun:stun.cloudflare.com:3478"] }];
    } catch {
      return [{ urls: ["stun:stun.cloudflare.com:3478"] }];
    }
  }

  private cleanName(value: unknown): string {
    if (typeof value !== "string") return "Player";
    const name = value.replace(/[<>\u0000-\u001f]/g, "").trim().slice(0, 18);
    return name || "Player";
  }

  private send(ws: WebSocket, value: unknown): void {
    if (ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(value));
  }
}

export interface Env {
  MATCHMAKER: DurableObjectNamespace<Matchmaker>;
  TURN_KEY_ID?: string;
  TURN_KEY_API_TOKEN?: string;
}
