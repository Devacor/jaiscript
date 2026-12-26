// Gator Quest in a web page (the site's Demos page), single player: the runner's network types and functions are not
// there, so these stand in for them and never connect.

class net_signal {
	void connect(string name, var receiver) { }
}

class net_server {
	net_signal on_client_connect;
	net_signal on_client_packet;
	net_signal on_client_disconnect;
	bool listen(int port, string address = "") { return false; }
	bool send(int client, string bytes) { return false; }
	void kick(int client, string reason = "") { }
	void pump() { }
	void close() { }
}

class net_channel {
	net_signal on_packet;
	net_signal on_disconnect;
	bool connect(string host, int port) { return false; }
	bool connected() { return false; }
	string status() { return "a web page opens no sockets"; }
	bool send(string bytes) { return false; }
	void pump() { }
	void close() { }
}

array<string> net_local_addresses() { return []; }
string net_host_name() { return ""; }

import "scripts/gq_cstate.jai";
ONLINE = false;
import "scripts/gatorquest.jai";
