<?php
/**
 * @file
 * Reading through the panel interface. Nothing here changes anything.
 *
 * An answer is built field by field from what is listed here. A loaded node is
 * never sent: a site's carries its servers, and with them their logins. What a
 * person gets is what the panel's own pages show that person: node access
 * decides about each object, and where a page asks for a permission as well,
 * so does the address.
 */

/**
 * The rows of one answer of a list.
 */
define('HOSTING_API_ROWS', 50);

/**
 * The log lines of one answer.
 */
define('HOSTING_API_LOG_LINES', 500);

/**
 * GET status: whether the interface answers and the panel takes changes.
 *
 * For the program itself, before anybody has signed in, so it says nothing
 * about any site or person.
 */
function hosting_api_read_status($request) {
  $why = hosting_api_write_refusal();
  $last = hosting_queue_last_run('dispatch');
  return array(
    'version' => HOSTING_API_VERSION,
    'has' => hosting_api_parts(),
    'takes_changes' => $why === '',
    // The same word a refused change would carry.
    'why_not' => $why === '' ? NULL : $why,
    'queue_last_run' => $last ? (int) $last : NULL,
    // Whether a task that waits is taken at all. When is for the server to say:
    // it runs the queue at a pace of its own. Read from the two switches alone,
    // to ask for the queues counts what is in each of them.
    'queue_on' => variable_get('hosting_dispatch_enabled', FALSE) && variable_get('hosting_queue_tasks_enabled', TRUE),
  );
}

/**
 * GET sites/<nid>: one site with its last tasks and backups, and what this
 * person may change of it.
 *
 * "with=actions" adds what GET sites/<nid>/tasks/available gives.
 */
function hosting_api_read_site($request) {
  module_load_include('inc', 'hosting_api', 'hosting_api.facts');
  $site = hosting_api_node($request['args'][0], 'site');
  $with = hosting_api_word($request['query'], 'with', array('actions'));
  $data = array('site' => hosting_api_site_facts($site));
  if ($with) {
    $actions = hosting_api_task_available(array('query' => array()) + $request);
    unset($actions['site']);
    $data['actions'] = $actions;
  }
  return $data;
}

/**
 * What the interface says about a site to a person who sees it.
 */
function hosting_api_site_facts($site) {
  $aliases = array();
  // Those a person has set, and those the panel makes from the site's name.
  foreach (array('aliases', 'aliases_automatic') as $kind) {
    $aliases[$kind] = isset($site->$kind) && is_array($site->$kind) ? array_values(array_map('hosting_api_text', $site->$kind)) : array();
  }
  $data = array(
    'nid' => (int) $site->nid,
    'name' => hosting_api_text($site->title),
    'address' => hosting_api_text(hosting_site_canonical_url($site)),
    'status' => hosting_api_site_status($site->site_status),
    'kind' => hosting_api_kind($site->platform),
    'client' => hosting_api_reference($site->client),
    'platform' => hosting_api_reference($site->platform),
    'profile' => hosting_api_reference($site->profile),
    'language' => $site->site_language ? array(
      'code' => hosting_api_text($site->site_language),
      'name' => hosting_api_text(_hosting_language_name($site->site_language)),
    ) : NULL,
    'database_server' => hosting_api_reference($site->db_server),
    'aliases' => $aliases['aliases'],
    'automatic_aliases' => $aliases['aliases_automatic'],
    'redirection' => !empty($site->redirection) ? hosting_api_text($site->redirection) : NULL,
    'created' => (int) $site->created,
    'verified' => hosting_api_time($site->verified),
  );
  module_load_include('inc', 'hosting_api', 'hosting_api.facts');
  $data += hosting_api_site_more($site);
  // Whether POST login-link would give one to this person.
  module_load_include('inc', 'hosting_api', 'hosting_api.task');
  $data['login_link'] = hosting_api_task_is_open($site, 'login-reset') && !hosting_task_outstanding($site->nid, 'login-reset') && hosting_api_task_login_kept($site);
  $data['tasks'] = hosting_api_site_tasks($site);
  $backups = hosting_api_backups($site, 10, NULL);
  $data['backups'] = $backups['backups'];
  $data['edit'] = NULL;
  // BOA closes the form of the panel's own site, by the page's address.
  if (node_access('update', $site) && !hosting_api_is_panel($site)) {
    module_load_include('inc', 'hosting_api', 'hosting_api.site');
    try {
      $data['edit'] = hosting_api_site_editable($site);
    }
    catch (HostingApiRefusal $e) {
      // The panel closes the form to this person, not the site.
    }
  }
  return $data;
}

/**
 * GET sites/<nid>/backups: every backup of a site, the newest first, and what
 * this person may do with them.
 */
function hosting_api_read_site_backups($request) {
  $site = hosting_api_node($request['args'][0], 'site');
  $after = isset($request['query']['after']) ? $request['query']['after'] : NULL;
  module_load_include('inc', 'hosting_api', 'hosting_api.task');
  module_load_include('inc', 'hosting_api', 'hosting_api.client');
  return array(
    'site' => hosting_api_reference($site->nid),
    // As the site is now; a task that waits already is another question.
    'may' => array(
      'make' => hosting_api_task_is_open($site, 'backup'),
      'restore' => hosting_api_task_is_open($site, 'restore'),
      'delete' => hosting_api_task_is_open($site, 'backup-delete'),
      'get' => hosting_api_backup_may_read($site),
    ),
  ) + hosting_api_backups($site, hosting_api_row_limit($request['query']), $after);
}

/**
 * GET tasks/<nid>: one task.
 */
function hosting_api_read_task($request) {
  return array('task' => hosting_api_task_facts(hosting_api_node($request['args'][0], 'task')));
}

/**
 * A text without what signs in, in the addresses it holds.
 *
 * That is a login in front of the host, and all behind a question mark, where
 * tokens stand: up to the next space, as a query can hold any other sign. A sign
 * that closes the sentence around an address stays.
 */
function hosting_api_hide_in_addresses($text) {
  return preg_replace_callback('#://(\S+)#', function ($found) {
    $address = rtrim($found[1], '.,;:!?)]}>"\'');
    $closing = (string) substr($found[1], strlen($address));
    $at = strrpos($address, '@');
    $query = strpos($address, '?');
    if ($at !== FALSE && $query !== FALSE && $at > $query) {
      // Which of the two it belongs to nobody can tell.
      return '://***' . $closing;
    }
    if ($at !== FALSE) {
      $address = '***' . substr($address, $at);
      $query = strpos($address, '?');
    }
    return '://' . ($query === FALSE ? $address : substr($address, 0, $query + 1) . '***') . $closing;
  }, $text);
}

/**
 * GET tasks/<nid>/log: what a task wrote, from the line after "after" on.
 *
 * The run the task page shows, with the kinds of lines that page shows. It is
 * over when "finished" is true and "next" is null.
 */
function hosting_api_read_task_log($request) {
  $task = hosting_api_node($request['args'][0], 'task');
  // The permission the task page shows its log with.
  if (!user_access('access task logs')) {
    hosting_api_refuse('not_allowed');
  }
  $query = db_select('hosting_task_log', 'l')
    ->fields('l', array('lid', 'type', 'message', 'timestamp'))
    ->condition('l.vid', $task->vid)
    ->condition('l.lid', (int) hosting_api_number($request['query'], 'after'), '>')
    ->orderBy('l.lid')
    ->range(0, HOSTING_API_LOG_LINES + 1);
  // Not set, the page shows every kind there is.
  $types = variable_get('hosting_task_logs_types_display', NULL);
  if (is_array($types)) {
    $types = array_filter($types);
    $query->condition('l.type', $types ? array_values($types) : array(''), 'IN');
  }
  $rows = $query->execute()->fetchAll();
  $next = hosting_api_cut($rows, HOSTING_API_LOG_LINES);
  $lines = array();
  foreach ($rows as $row) {
    $lines[] = array(
      'line' => (int) $row->lid,
      'type' => hosting_api_text($row->type),
      'time' => (int) $row->timestamp,
      'text' => hosting_api_hide_in_addresses(hosting_api_plain($row->message)),
    );
  }
  return array(
    'status' => hosting_api_task_status($task->task_status),
    'finished' => hosting_api_task_is_finished($task->task_status),
    'lines' => $lines,
    'next' => $next ? (string) $next->lid : NULL,
  );
}

/**
 * A node of one type that this person may see; anything else is "not found".
 */
function hosting_api_node($nid, $type) {
  $node = node_load($nid);
  if (!$node || $node->type !== $type || !node_access('view', $node)) {
    hosting_api_refuse('not_found');
  }
  return $node;
}

/**
 * The name of an object the panel's page names, and its number.
 *
 * The page shows the name to whoever sees the object it belongs to, and links
 * it only for who may see the named one: the number is NULL for the others.
 *
 * @return array|null
 *   Keys nid and name, or NULL when there is no such object.
 */
function hosting_api_reference($nid) {
  $object = hosting_api_object($nid);
  return $object ? array('nid' => $object['nid'], 'name' => $object['name']) : NULL;
}

/**
 * The type, name and number of an object, each read once a call.
 */
function hosting_api_object($nid) {
  $objects = &drupal_static(__FUNCTION__, array());
  $nid = (int) $nid;
  if (!array_key_exists($nid, $objects)) {
    $node = $nid ? node_load($nid) : FALSE;
    $objects[$nid] = NULL;
    if ($node) {
      $name = $node->type === 'site' ? hosting_site_canonical_url($node) : $node->title;
      if (isset($node->human_name) && strlen($node->human_name)) {
        $name = $node->human_name;
      }
      $objects[$nid] = array(
        'type' => $node->type,
        'nid' => node_access('view', $node) ? $nid : NULL,
        'name' => hosting_api_text($name),
      );
    }
  }
  return $objects[$nid];
}

/**
 * Reads the objects a list names all at once, for hosting_api_object().
 *
 * A server has a name of its own beside its title, so it is loaded when it is
 * asked for; lists name few.
 */
function hosting_api_read_objects($nids) {
  $objects = &drupal_static('hosting_api_object', array());
  $nids = array_diff(array_unique(array_map('intval', $nids)), array_keys($objects), array(0));
  if (!$nids) {
    return;
  }
  $rows = db_query("SELECT * FROM {node} WHERE nid IN (:nids) AND type <> 'server'", array(':nids' => $nids))->fetchAll();
  $sites = array();
  foreach ($rows as $row) {
    if ($row->type === 'site') {
      $sites[] = $row;
    }
  }
  $addresses = hosting_api_site_addresses($sites);
  foreach ($rows as $row) {
    $objects[(int) $row->nid] = array(
      'type' => $row->type,
      'nid' => node_access('view', $row) ? (int) $row->nid : NULL,
      'name' => hosting_api_text($row->type === 'site' ? $addresses[$row->vid] : $row->title),
    );
  }
}

/**
 * The address each listed site is served at, keyed by revision number.
 *
 * Read for all rows at once, as the panel's list does: loading fifty sites
 * runs every module's load hooks fifty times.
 */
function hosting_api_site_addresses($rows) {
  $sites = array();
  foreach ($rows as $row) {
    $sites[$row->vid] = (object) array('title' => $row->title, 'redirection' => '', 'aliases' => array());
  }
  if ($sites && module_exists('hosting_alias')) {
    $found = db_query('SELECT vid, alias, redirection FROM {hosting_site_alias} WHERE vid IN (:vids)', array(':vids' => array_keys($sites)));
    foreach ($found as $alias) {
      if ($sites[$alias->vid]->redirection === '' && !empty($alias->redirection)) {
        $sites[$alias->vid]->redirection = $alias->redirection;
      }
      $sites[$alias->vid]->aliases[] = $alias->alias;
    }
  }
  return array_map('hosting_site_canonical_url', $sites);
}

/**
 * The tasks shown with a site.
 *
 * With the permission for the panel's lists of tasks: the ten newest. Without
 * it, what the site's page shows that person: how the last task of each type
 * ended, with no number, time or name.
 */
function hosting_api_site_tasks($site) {
  if (user_access('access task logs')) {
    $rows = hosting_api_task_rows($site->nid, 10, NULL);
    // Those of a platform that is open to all belong to the host alone, and its
    // page tells everybody how they ended.
    if ($rows || $site->type !== 'platform') {
      return hosting_api_task_rows_facts($rows);
    }
  }
  $tasks = array();
  foreach (hosting_task_fetch_tasks($site->nid) as $type => $info) {
    if (isset($info['nid']) && !empty($info['title'])) {
      $tasks[] = array(
        'nid' => NULL,
        'type' => $type,
        'title' => hosting_api_plain($info['title']),
        'status' => hosting_api_task_status($info['task_status']),
      );
    }
  }
  return $tasks;
}

/**
 * Rows of tasks this person may see, the newest first.
 */
function hosting_api_task_rows($rid, $limit, $after) {
  $query = hosting_api_task_columns(hosting_api_task_query());
  if ($rid) {
    $query->condition('t.rid', $rid);
  }
  if ($after) {
    $query->condition('n.nid', $after, '<');
  }
  return $query->orderBy('n.nid', 'DESC')
    ->range(0, $limit)
    ->execute()
    ->fetchAll();
}

/**
 * The tasks this person may see.
 */
function hosting_api_task_query() {
  $query = db_select('node', 'n');
  $query->join('hosting_task', 't', 't.vid = n.vid');
  return $query->condition('n.type', 'task')
    ->condition('n.status', NODE_PUBLISHED)
    ->addTag('node_access');
}

/**
 * Adds to a query of tasks what hosting_api_task_facts() reads.
 */
function hosting_api_task_columns($query) {
  $columns = array('vid', 'task_type', 'rid', 'task_status', 'executed', 'delta');
  // The column is missing until the panel's database update has run.
  if (_hosting_task_has_queued_by()) {
    $columns[] = 'queued_by';
  }
  return $query->fields('n', array('nid', 'created', 'changed'))->fields('t', $columns);
}

/**
 * What the interface says about each of some rows of tasks.
 */
function hosting_api_task_rows_facts($rows) {
  $named = array();
  foreach ($rows as $row) {
    $named[] = $row->rid;
  }
  hosting_api_read_objects($named);
  module_load_include('inc', 'hosting_api', 'hosting_api.makes');
  $makes = hosting_api_makes($rows);
  $facts = array();
  foreach ($rows as $i => $row) {
    $facts[$i] = hosting_api_task_facts($row, $makes[$i]);
  }
  return $facts;
}

/**
 * What the panel calls a type of task.
 */
function hosting_api_task_title($kind, $type) {
  $types = $kind !== '' ? hosting_available_tasks($kind) : array();
  return hosting_api_plain(isset($types[$type]['title']) ? $types[$type]['title'] : $type);
}

/**
 * A task that is somebody's already, or NULL for who may not see tasks.
 */
function hosting_api_task_shown($task) {
  return node_access('view', $task) ? hosting_api_task_facts($task) : NULL;
}

/**
 * What the interface says about a task, from its row or its loaded node.
 *
 * @param array|null $makes
 *   What hosting_api_makes() says of it, where that was asked for many at once.
 */
function hosting_api_task_facts($task, $makes = NULL) {
  if ($makes === NULL) {
    module_load_include('inc', 'hosting_api', 'hosting_api.makes');
    list($makes) = hosting_api_makes(array($task));
  }
  $object = hosting_api_object($task->rid);
  $started = $task->task_status != HOSTING_TASK_QUEUED ? hosting_api_time($task->executed) : NULL;
  return array(
    'nid' => (int) $task->nid,
    'type' => $task->task_type,
    'title' => hosting_api_task_title($object ? $object['type'] : '', $task->task_type),
    'object' => $object,
    'status' => hosting_api_task_status($task->task_status),
    'finished' => hosting_api_task_is_finished($task->task_status),
    'queued_by' => hosting_api_plain(hosting_task_queued_by_label(isset($task->queued_by) ? $task->queued_by : '', $task->created)),
    'created' => (int) $task->created,
    'started' => $started,
    'seconds' => ($started && isset($task->delta) && hosting_api_task_is_finished($task->task_status)) ? (int) $task->delta : NULL,
    'makes' => $makes,
  );
}

/**
 * The systems that are not Drupal, and the question that knows a platform of each.
 */
function hosting_api_kinds() {
  return array(
    'static' => 'hosting_static_platform_is_static',
    'backdrop' => 'hosting_backdrop_platform_is_backdrop',
    'grav' => 'hosting_grav_platform_is_grav',
    'textpattern' => 'hosting_txp_platform_is_txp',
  );
}

/**
 * The word for the system of a platform, which its sites share.
 */
function hosting_api_kind($platform) {
  foreach (hosting_api_kinds() as $word => $is) {
    if (function_exists($is) && $is($platform)) {
      return $word;
    }
  }
  return 'drupal';
}

/**
 * The folder of the account this panel belongs to.
 *
 * Its panel lies below aegir/ in it, its own code below static/, what its host
 * has built below distro/.
 */
function hosting_api_account_folder() {
  return (string) strstr(DRUPAL_ROOT . '/', '/aegir/', TRUE);
}

/**
 * Whether a site is the panel itself.
 */
function hosting_api_is_panel($site) {
  $profile = node_load($site->profile);
  return $profile && isset($profile->short_name) && $profile->short_name === 'hostmaster';
}

/**
 * Backups of a site, the newest first, from the one after a bookmark on.
 *
 * Never the name of the file: the panel shows none.
 */
function hosting_api_backups($site, $limit, $after) {
  // The panel offers no backups of its own site.
  if (hosting_api_is_panel($site)) {
    return array('backups' => array(), 'next' => NULL, 'total' => 0);
  }
  $columns = array('bid', 'description', 'size', 'timestamp', 'filename');
  if (db_field_exists('hosting_site_backups', 'backup_mode')) {
    $columns[] = 'backup_mode';
  }
  $query = db_select('hosting_site_backups', 'b')
    ->fields('b', $columns)
    ->condition('b.site', $site->nid)
    ->orderBy('b.timestamp', 'DESC')
    ->orderBy('b.bid', 'DESC')
    ->range(0, $limit + 1);
  if ($after !== NULL) {
    // An imported backup can be older than its number says, so the bookmark
    // holds both.
    if (!preg_match('/^([0-9]{1,10})-([1-9][0-9]{0,9})$/D', $after, $mark)) {
      hosting_api_refuse('bad_request', 'The field after takes the value of "next" from the answer before.');
    }
    $query->condition(db_or()
      ->condition('b.timestamp', $mark[1], '<')
      ->condition(db_and()->condition('b.timestamp', $mark[1])->condition('b.bid', $mark[2], '<')));
  }
  $rows = $query->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);
  $holds = array(
    'backup_mysqldump_only' => 'database',
    'site_files_without_db_backup' => 'files',
  );
  module_load_include('inc', 'hosting_api', 'hosting_api.backup');
  $may_read = hosting_api_backup_may_read($site);
  $backups = array();
  foreach ($rows as $row) {
    $mode = isset($row->backup_mode) ? $row->backup_mode : '';
    $backups[] = array(
      'bid' => (int) $row->bid,
      'description' => hosting_api_text($row->description),
      'size' => (int) $row->size,
      'created' => (int) $row->timestamp,
      // The one half a partial backup holds; NULL for any other.
      'only' => isset($holds[$mode]) ? $holds[$mode] : NULL,
      // Whether its file can be read now; NULL for who may not read it.
      'ready' => $may_read ? hosting_api_backup_file((array) $row) !== FALSE : NULL,
    );
  }
  return array(
    'backups' => $backups,
    'next' => $next ? $next->timestamp . '-' . $next->bid : NULL,
    'total' => (int) db_query('SELECT COUNT(bid) FROM {hosting_site_backups} WHERE site = :nid', array(':nid' => $site->nid))->fetchField(),
  );
}

/**
 * Cuts a list to its limit, which it was read one row past.
 *
 * @return object|null
 *   The last row kept when there are more behind it, else NULL.
 */
function hosting_api_cut(&$rows, $limit = HOSTING_API_ROWS) {
  if (count($rows) <= $limit) {
    return NULL;
  }
  $rows = array_slice($rows, 0, $limit);
  return $rows[$limit - 1];
}

/**
 * A field of the query that holds the number of a node or a line.
 */
function hosting_api_number($query, $name) {
  if (!isset($query[$name])) {
    return NULL;
  }
  if (!preg_match('/^[1-9][0-9]{0,9}$/D', $query[$name])) {
    hosting_api_refuse('bad_request', 'The field ' . $name . ' takes a number.');
  }
  return (int) $query[$name];
}

/**
 * The word for a site's status.
 */
function hosting_api_site_status($status) {
  $words = array(
    HOSTING_SITE_DELETED => 'deleted',
    HOSTING_SITE_DISABLED => 'disabled',
    HOSTING_SITE_QUEUED => 'queued',
    HOSTING_SITE_ENABLED => 'enabled',
  );
  return isset($words[$status]) ? $words[$status] : 'unknown';
}

/**
 * The word for a task's status: success, warning, error, processing, queued.
 */
function hosting_api_task_status($status) {
  $word = hosting_task_status_name($status);
  return is_string($word) && $word !== '' ? $word : 'unknown';
}

/**
 * Whether a task has ended, however it ended.
 */
function hosting_api_task_is_finished($status) {
  return $status != HOSTING_TASK_QUEUED && $status != HOSTING_TASK_PROCESSING;
}

/**
 * A time, or NULL for one that never came.
 */
function hosting_api_time($time) {
  return $time ? (int) $time : NULL;
}

/**
 * A name or a text somebody typed, as it is stored; the caller escapes it.
 */
function hosting_api_text($text) {
  $text = (string) $text;
  return drupal_validate_utf8($text) ? $text : (string) preg_replace('/[^\x20-\x7E]/', '?', $text);
}

/**
 * A text the panel shows as HTML, without its markup.
 */
function hosting_api_plain($text) {
  return decode_entities(filter_xss(hosting_api_text($text), array()));
}
