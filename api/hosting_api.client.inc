<?php
/**
 * @file
 * Clients through the panel interface: the sites and people of each, and the
 * platforms it may use.
 *
 * All of it goes through the panel's own forms, built and submitted as the
 * person: what a form does not offer that person is refused by its name, and
 * what it checks is checked by the form. The last functions do that for every
 * form whose fields stand in a table; the people's file uses them too.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.read');

/**
 * How many clients a platform's list gives to choose from.
 */
define('HOSTING_API_CHOICES', 100);

/**
 * What a caller may send for a client, and where the client form has it.
 *
 * Keyed by the field's name:
 * - the name of the form's control, as form_set_error() writes it.
 * - what it takes: text, secret (never given back), yes (true or false), ticks
 *   (some numbers of its choices), choice (one of them).
 * - label: what it is called where the form leaves that to the page.
 */
function hosting_api_client_fields($new) {
  $fields = array(
    'name' => array('title', 'text'),
    'internal_name' => array('uname', 'text'),
  );
  if ($new) {
    return $fields + array('mail' => array('email', 'text'));
  }
  return $fields + array(
    'add_person' => array('new_user', 'text'),
    'remove_people' => array('users', 'ticks', 'label' => 'Take people off this client'),
  );
}

/**
 * GET clients: the clients this person may see, by name.
 */
function hosting_api_client_list($request) {
  // The permission of the panel's own list of clients.
  if (!user_access('view client')) {
    hosting_api_refuse('not_allowed');
  }
  $query = db_select('node', 'n');
  $query->join('hosting_client', 'c', 'c.vid = n.vid');
  $query->condition('n.type', 'client')->addTag('node_access');
  if (isset($request['query']['name'])) {
    $like = '%' . db_like($request['query']['name']) . '%';
    $query->condition(db_or()->condition('n.title', $like, 'LIKE')->condition('c.uname', $like, 'LIKE'));
  }
  $total = (int) $query->countQuery()->execute()->fetchField();
  $query->fields('n', array('nid', 'title'))->fields('c', array('uname'));
  list($rows, $next) = hosting_api_page_by_name($query, $request['query'], 'n.title', 'n.nid');
  $nids = array();
  foreach ($rows as $row) {
    $nids[] = (int) $row->nid;
  }
  $sites = hosting_api_client_sites($nids);
  $people = hosting_api_client_people($nids);
  $clients = array();
  foreach ($rows as $row) {
    $clients[] = array(
      'nid' => (int) $row->nid,
      'name' => hosting_api_text($row->title),
      'internal_name' => hosting_api_text($row->uname),
      'sites' => $sites === NULL ? NULL : $sites[$row->nid],
      'people' => $people[$row->nid],
    );
  }
  return array('clients' => $clients, 'next' => $next, 'total' => $total);
}

/**
 * GET clients/<nid>: one client, and what this person may change of it.
 */
function hosting_api_client_read($request) {
  return array('client' => hosting_api_client_facts(hosting_api_node($request['args'][0], 'client')));
}

/**
 * GET options/client: what the form for a new client asks.
 */
function hosting_api_client_options($request) {
  hosting_api_client_check_may_create();
  $offer = hosting_api_form_offer(hosting_api_client_fields(TRUE), hosting_api_form_look('client_node_form', array(hosting_api_client_blank())));
  foreach ($offer as $i => $field) {
    if ($field['name'] === 'internal_name') {
      // Left out, it is made of the name.
      $offer[$i]['required'] = FALSE;
    }
  }
  return array('fields' => $offer);
}

/**
 * The internal name that page would make of a name.
 */
function hosting_api_client_internal_name($name, $rule, $length) {
  $made = preg_replace('@' . $rule['replace_pattern'] . '@', $rule['replace'], drupal_strtolower($name));
  // Of nothing PHP 5.6 gives FALSE here, which a form takes for a value, and
  // does not say that the field is missing.
  return (string) substr($made, 0, $length);
}

/**
 * POST clients: a new client, and with an e-mail address a login for it.
 */
function hosting_api_client_create($request) {
  hosting_api_client_check_may_create();
  $fields = hosting_api_client_fields(TRUE);
  $sent = hosting_api_form_sent($request['body'], $fields);
  $values = hosting_api_form_values($sent, $fields);
  $blank = hosting_api_client_blank();
  $controls = hosting_api_form_look('client_node_form', array(clone $blank));
  $name = isset($sent['name']) ? $sent['name'] : '';
  if (!isset($sent['internal_name']) && isset($controls['uname'])) {
    // The page's own script makes it of the name in the same way.
    $values['uname'] = hosting_api_client_internal_name($name, $controls['uname']['#machine_name'], $controls['uname']['#maxlength']);
  }
  $mail = isset($sent['mail']) ? trim($sent['mail']) : '';
  if ($mail !== '') {
    // The form asks for it twice, against a slip of the hand.
    $values['email_confirm'] = $values['email'];
    $login = hosting_client_sanitize(isset($values['uname']) ? $values['uname'] : $name);
    if ($login !== '' && user_load_by_name($login)) {
      hosting_api_refuse('name_taken', '', array('internal_name' => 'There is a login of this name already, and the login of the new client would get it.'));
    }
  }
  $state = hosting_api_client_submit($blank, $values, $sent, $fields);
  if (empty($state['nid'])) {
    throw new Exception('The client form saved nothing and gave no reason.');
  }
  $warnings = hosting_api_form_warnings();
  $client = hosting_api_client_again($state['nid']);
  $person = NULL;
  $account = $mail !== '' ? user_load_by_mail($mail) : FALSE;
  if ($account) {
    $person = array('uid' => (int) $account->uid, 'name' => hosting_api_text($account->name));
    if (!variable_get('hosting_client_send_welcome', FALSE)) {
      $warnings[] = 'The login ' . $person['name'] . ' was made for this client. Nobody knows its password and no mail was sent: set a password and hand it over.';
    }
  }
  return array(
    'object' => $client->nid,
    'task' => 0,
    'data' => array(
      'client' => hosting_api_client_facts($client),
      'person' => $person,
      'warnings' => array_merge($warnings, hosting_api_client_shares_login($client)),
    ),
  );
}

/**
 * POST clients/<nid>: changes the fields that are sent and leaves the others.
 */
function hosting_api_client_edit($request) {
  $client = hosting_api_node($request['args'][0], 'client');
  if (!hosting_api_page_is_open('node/' . $client->nid . '/edit')) {
    hosting_api_refuse('not_allowed');
  }
  $body = $request['body'];
  hosting_api_check_revision($body, hosting_api_client_revision($client), function () use ($client) {
    return hosting_api_client_editable($client);
  });
  unset($body['revision']);
  $fields = hosting_api_client_fields(FALSE);
  $sent = hosting_api_form_sent($body, $fields);
  hosting_api_client_check_people($client, $sent);
  $before = $client->uname;
  $people = array_keys(hosting_client_users($client));
  hosting_api_client_submit($client, hosting_api_form_values($sent, $fields), $sent, $fields);
  $warnings = hosting_api_form_warnings();
  $client = hosting_api_client_again($client->nid);
  $added = isset($sent['add_person']) && trim($sent['add_person']) !== '' ? user_load_by_name(trim($sent['add_person'])) : FALSE;
  $wanted = array_merge(array_diff($people, isset($sent['remove_people']) ? $sent['remove_people'] : array()), $added ? array($added->uid) : array());
  $now = array_keys(hosting_client_users($client));
  if (array_diff($wanted, $now) || array_diff($now, $wanted)) {
    throw new Exception('The client form left other people in the client than was asked for.');
  }
  if ($client->uname !== $before) {
    $warnings[] = hosting_api_client_moves($before, $client->uname);
    $warnings = array_merge($warnings, hosting_api_client_shares_login($client));
  }
  if ($added && $client->nid == HOSTING_ADMIN_CLIENT) {
    $warnings[] = 'Who belongs to this client sees the sites, tasks and platforms of every client in this control panel.';
  }
  return array(
    'object' => $client->nid,
    'task' => 0,
    'data' => array(
      // Whoever has just left the client may not see it any more.
      'client' => node_access('view', $client) ? hosting_api_client_facts($client) : array('nid' => NULL, 'name' => hosting_api_text($client->title)),
      'warnings' => $warnings,
    ),
  );
}

/**
 * POST clients/<nid>/delete: removes a client that no site belongs to.
 */
function hosting_api_client_delete($request) {
  $client = hosting_api_node($request['args'][0], 'client');
  $state = hosting_api_client_deletable($client);
  if (!$state) {
    hosting_api_refuse('not_allowed');
  }
  if (!$state['open']) {
    hosting_api_refuse('not_allowed', $state['why']);
  }
  hosting_api_check_confirm($request['body'], $client->title);
  module_load_include('inc', 'node', 'node.pages');
  hosting_api_form_submit('node_delete_confirm', array($client), array(), t('Delete'), array(), array());
  if (db_query('SELECT nid FROM {node} WHERE nid = :nid', array(':nid' => $client->nid))->fetchField()) {
    throw new Exception('The delete form removed no client and gave no reason.');
  }
  return array(
    'object' => $client->nid,
    'task' => 0,
    'data' => array('deleted' => array('nid' => (int) $client->nid, 'name' => hosting_api_text($client->title))),
  );
}

/**
 * GET platforms/<nid>/clients: which clients may use a platform.
 */
function hosting_api_client_platform_read($request) {
  return hosting_api_client_platform_facts(hosting_api_client_platform($request['args'][0]));
}

/**
 * POST platforms/<nid>/clients: puts a client on the list, takes others off.
 *
 * A platform whose list is empty is open to every client. Two people who each
 * take off one of the last two would open it without knowing, so the revision
 * of the list is asked for.
 */
function hosting_api_client_platform_edit($request) {
  $platform = hosting_api_client_platform($request['args'][0]);
  $before = hosting_api_client_platform_facts($platform);
  $body = $request['body'];
  hosting_api_check_revision($body, $before['revision'], function () use ($before) {
    return $before;
  });
  unset($body['revision']);
  $fields = array('add' => array('new_client', 'number'), 'remove' => array('clients', 'ticks'));
  $sent = hosting_api_form_sent($body, $fields);
  $listed = isset($platform->clients) ? array_map('intval', array_values($platform->clients)) : array();
  $off = isset($sent['remove']) ? $sent['remove'] : array();
  $wrong = array();
  foreach ($off as $i => $nid) {
    if (!in_array($nid, $listed, TRUE)) {
      $wrong['remove.' . $i] = 'This client is not on the list.';
    }
  }
  if (isset($sent['add'])) {
    $client = node_load($sent['add']);
    if (!$client || $client->type !== 'client' || !node_access('view', $client)) {
      $wrong['add'] = 'There is no such client.';
    }
    elseif (in_array($sent['add'], $listed, TRUE)) {
      $wrong['add'] = 'This client is on the list already.';
    }
  }
  elseif (!$off) {
    $wrong['add'] = 'Name a client to put on the list, or some to take off.';
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  hosting_api_form_submit('hosting_client_platform_access_form', array($platform), hosting_api_form_values($sent, $fields), t('Apply'), $sent, $fields);
  $warnings = hosting_api_form_warnings();

  // Who sees the platform hangs on the list.
  drupal_static_reset('node_access');
  $platform = node_load($platform->nid, NULL, TRUE);
  $after = hosting_api_client_platform_facts($platform);
  $wanted = array_merge(array_diff($listed, $off), isset($sent['add']) ? array($sent['add']) : array());
  $now = isset($platform->clients) ? array_map('intval', array_values($platform->clients)) : array();
  if (array_diff($wanted, $now) || array_diff($now, $wanted)) {
    throw new Exception('The form for the clients of a platform left another list than was asked for.');
  }
  if ($after['everybody'] && !$before['everybody']) {
    $warnings[] = 'No client is on the list any more: every client may use this platform now.';
  }
  elseif ($before['everybody'] && !$after['everybody']) {
    $warnings[] = 'Only the clients on the list may use this platform now. Until now every client could.';
  }
  return array('object' => $platform->nid, 'task' => 0, 'data' => $after + array('warnings' => $warnings));
}

/**
 * Whether the form for a new client opens for this person.
 */
function hosting_api_client_check_may_create() {
  if (!hosting_api_page_is_open('node/add/client')) {
    hosting_api_refuse('not_allowed');
  }
}

/**
 * The node the form for a new client starts from, as Drupal's page makes it.
 */
function hosting_api_client_blank() {
  return (object) array(
    'uid' => $GLOBALS['user']->uid,
    'name' => $GLOBALS['user']->name,
    'type' => 'client',
    'language' => LANGUAGE_NONE,
  );
}

/**
 * Submits the client form as this person, or refuses with what it says.
 */
function hosting_api_client_submit($client, $values, $sent, $fields) {
  module_load_include('inc', 'node', 'node.pages');
  $nid = isset($client->nid) ? $client->nid : 0;
  // Of names that are taken, and nothing else, the code says so.
  $is_taken = function ($said) use ($nid, $values) {
    $title = isset($values['title']) ? $values['title'] : '';
    $uname = hosting_client_sanitize(isset($values['uname']) ? $values['uname'] : $title);
    $taken = array(
      'name' => db_query("SELECT nid FROM {node} WHERE type = 'client' AND title = :title AND nid <> :nid", array(':title' => $title, ':nid' => $nid))->fetchField(),
      'internal_name' => db_query('SELECT nid FROM {hosting_client} WHERE uname = :uname AND nid <> :nid', array(':uname' => $uname, ':nid' => $nid))->fetchField(),
    );
    return !array_diff_key($said, array_filter($taken));
  };
  try {
    return hosting_api_form_submit('client_node_form', array(clone $client), $values, t('Save'), $sent, $fields, $is_taken);
  }
  catch (PDOException $e) {
    if (isset($e->errorInfo[0]) && $e->errorInfo[0] == '23000') {
      // Somebody else took it in this moment: the form had found it free.
      hosting_api_refuse('name_taken', '', array('internal_name' => 'This name is taken.'));
    }
    throw $e;
  }
}

/**
 * A client as it is stored now, and who may see it asked anew.
 */
function hosting_api_client_again($nid) {
  drupal_static_reset('node_access');
  drupal_static_reset('hosting_client_node_grants');
  drupal_static_reset('hosting_api_object');
  return node_load($nid, NULL, TRUE);
}

/**
 * What the interface says about a client to a person who sees it.
 */
function hosting_api_client_facts($client) {
  $sites = hosting_api_client_sites(array($client->nid));
  $people = hosting_api_client_people(array($client->nid));
  return array(
    'nid' => (int) $client->nid,
    'name' => hosting_api_text($client->title),
    'internal_name' => hosting_api_text($client->uname),
    'sites' => $sites === NULL ? NULL : $sites[$client->nid],
    'people' => $people[$client->nid],
    'edit' => hosting_api_client_editable($client),
    'delete' => hosting_api_client_deletable($client),
  );
}

/**
 * How many sites each client has, of those this person may see.
 *
 * @return array|null
 *   Keyed by client; NULL for who may not list sites.
 */
function hosting_api_client_sites($nids) {
  if (!user_access('view site')) {
    return NULL;
  }
  $counts = array_fill_keys($nids, 0);
  if ($nids) {
    $query = db_select('node', 'n');
    $query->join('hosting_site', 's', 's.vid = n.vid');
    $query->fields('s', array('client'))
      ->condition('n.type', 'site')
      ->condition('n.status', NODE_PUBLISHED)
      ->condition('s.status', HOSTING_SITE_DELETED, '<>')
      ->condition('s.client', $nids, 'IN')
      ->groupBy('s.client')
      ->addTag('node_access');
    $query->addExpression('COUNT(n.nid)', 'sites');
    foreach ($query->execute() as $row) {
      $counts[$row->client] = (int) $row->sites;
    }
  }
  return $counts;
}

/**
 * The people of each client, by name.
 *
 * The client's page names them to whoever sees it, and links one to who may
 * open that person's page: the number is NULL for the others.
 */
function hosting_api_client_people($nids) {
  $people = array_fill_keys($nids, array());
  if (!$nids) {
    return $people;
  }
  $all = user_access('access user profiles');
  $rows = db_query('SELECT DISTINCT h.client, u.uid, u.name FROM {hosting_client_user} h INNER JOIN {users} u ON u.uid = h.user WHERE h.client IN (:nids) ORDER BY u.name', array(':nids' => $nids));
  foreach ($rows as $row) {
    $people[$row->client][] = array(
      'uid' => $all || $row->uid == $GLOBALS['user']->uid ? (int) $row->uid : NULL,
      'name' => hosting_api_text($row->name),
    );
  }
  return $people;
}

/**
 * What a person may change of a client, with the revision an edit sends back.
 *
 * @return array|null
 *   NULL for who may change nothing of it.
 */
function hosting_api_client_editable($client) {
  if (!hosting_api_page_is_open('node/' . $client->nid . '/edit')) {
    return NULL;
  }
  $offer = hosting_api_form_offer(hosting_api_client_fields(FALSE), hosting_api_form_look('client_node_form', array(clone $client)));
  foreach ($offer as $i => $field) {
    if ($field['name'] === 'remove_people') {
      foreach (hosting_client_users($client) as $uid => $name) {
        $offer[$i]['choices'][] = array('value' => (int) $uid, 'label' => hosting_api_text($name));
      }
    }
  }
  return array('revision' => hosting_api_client_revision($client), 'fields' => $offer);
}

/**
 * A mark of everything an edit can change: it differs when any of it does.
 */
function hosting_api_client_revision($client) {
  $people = array_map('intval', array_keys(hosting_client_users($client)));
  sort($people);
  return hosting_api_mark(array((string) $client->title, (string) $client->uname, $people));
}

/**
 * Whether this person can delete a client, and if not now, why.
 *
 * @return array|null
 *   NULL for who may never.
 */
function hosting_api_client_deletable($client) {
  if (!hosting_api_page_is_open('node/' . $client->nid . '/delete')) {
    return NULL;
  }
  $why = hosting_node_delete_refusal($client);
  return array('open' => $why === FALSE, 'why' => $why === FALSE ? NULL : hosting_api_form_words($why));
}

/**
 * Refuses people the form would pass over.
 *
 * User 1 joins and leaves a client as on the panel's page. What belongs to its
 * own account is closed where people are changed.
 */
function hosting_api_client_check_people($client, $sent) {
  if (!user_access('edit client users')) {
    // The form refuses both fields, and nothing is told about anybody.
    return;
  }
  $people = hosting_client_users($client);
  $wrong = array();
  foreach (isset($sent['remove_people']) ? $sent['remove_people'] : array() as $i => $uid) {
    if (!isset($people[$uid])) {
      $wrong['remove_people.' . $i] = 'This person does not belong to this client.';
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
}

/**
 * The end of the shell login's name that BOA makes of an internal name.
 *
 * It keeps letters and digits alone.
 */
function hosting_api_client_login($uname) {
  return preg_replace('/[^a-z0-9]/', '', strtolower($uname));
}

/**
 * What another internal name does on the server.
 */
function hosting_api_client_moves($from, $to) {
  $old = hosting_api_client_login($from);
  $new = hosting_api_client_login($to);
  $say = 'The internal name is also the name of a folder on the server and of the shell login of this client. Its sites move to the new folder one by one, each with its next Verify.';
  if ($old === $new) {
    return $say . ' The shell login keeps its name.';
  }
  return $say . ' With the first of them the login that ends in .' . $new . ' is made, with a password of its own. The one that ends in .' . $old . ' is removed when the last site has left the old folder.';
}

/**
 * A warning when another client's internal name leads to the same shell login.
 */
function hosting_api_client_shares_login($client) {
  $login = hosting_api_client_login($client->uname);
  $others = db_query("SELECT c.nid, c.uname FROM {hosting_client} c INNER JOIN {node} n ON n.vid = c.vid WHERE n.type = 'client' AND n.nid <> :nid", array(':nid' => $client->nid));
  foreach ($others as $other) {
    if ($login !== '' && hosting_api_client_login($other->uname) === $login) {
      $found = hosting_api_reference($other->nid);
      $name = $found && $found['nid'] ? 'the client ' . $found['name'] : 'another client';
      return array('The shell login of a client has the letters and digits of its internal name, and those of ' . $name . ' are the same: both would have one login, which reaches the sites of only one of them. Choose an internal name that differs in a letter or a digit.');
    }
  }
  return array();
}

/**
 * A platform whose list of clients this person may change.
 */
function hosting_api_client_platform($nid) {
  $platform = hosting_api_node($nid, 'platform');
  if (hosting_api_is_panel_platform($platform)) {
    hosting_api_refuse('not_allowed', 'The panel\'s own platform is not changed here.');
  }
  if (!hosting_api_page_is_open('node/' . $platform->nid . '/clients')) {
    hosting_api_refuse('not_allowed');
  }
  return $platform;
}

/**
 * Whether the panel runs on a platform.
 */
function hosting_api_is_panel_platform($platform) {
  if (isset($platform->publish_path) && rtrim($platform->publish_path, '/') === DRUPAL_ROOT) {
    return TRUE;
  }
  return (bool) db_query("SELECT s.nid FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid INNER JOIN {hosting_package} p ON p.nid = s.profile WHERE s.platform = :nid AND s.status <> :deleted AND p.short_name = 'hostmaster'", array(
    ':nid' => $platform->nid,
    ':deleted' => HOSTING_SITE_DELETED,
  ))->fetchField();
}

/**
 * The platforms the panel runs on, keyed by number.
 *
 * They are no place for a site, whatever a form of the panel lists.
 */
function hosting_api_platform_panels() {
  $panels = &drupal_static(__FUNCTION__);
  if (!isset($panels)) {
    // One question for every platform: hosting_api_is_panel_platform() of each.
    $panels = array();
    foreach (db_query('SELECT p.nid, p.publish_path FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid') as $row) {
      if (rtrim($row->publish_path, '/') === DRUPAL_ROOT) {
        $panels[$row->nid] = TRUE;
      }
    }
    $panels += array_fill_keys(db_query("SELECT DISTINCT s.platform FROM {hosting_site} s INNER JOIN {node} n ON n.vid = s.vid INNER JOIN {hosting_package} p ON p.nid = s.profile WHERE s.status <> :deleted AND p.short_name = 'hostmaster'", array(':deleted' => HOSTING_SITE_DELETED))->fetchCol(), TRUE);
  }
  return $panels;
}

/**
 * Who may use a platform, and which clients this person may put on its list.
 */
function hosting_api_client_platform_facts($platform) {
  $listed = isset($platform->clients) ? array_map('intval', array_values($platform->clients)) : array();
  sort($listed);
  $clients = array();
  foreach ($listed as $nid) {
    $client = hosting_api_reference($nid);
    // One that is gone can still be on the list, and keeps it from being empty.
    $clients[] = array('nid' => $nid, 'name' => $client ? $client['name'] : NULL);
  }
  $query = db_select('node', 'n')
    ->fields('n', array('nid', 'title'))
    ->condition('n.type', 'client')
    ->condition('n.status', NODE_PUBLISHED)
    ->orderBy('n.title')
    ->orderBy('n.nid')
    ->range(0, HOSTING_API_CHOICES + 1)
    ->addTag('node_access');
  if ($listed) {
    $query->condition('n.nid', $listed, 'NOT IN');
  }
  $rows = $query->execute()->fetchAll();
  $more = (bool) hosting_api_cut($rows, HOSTING_API_CHOICES);
  $choices = array();
  foreach ($rows as $row) {
    $choices[] = array('nid' => (int) $row->nid, 'name' => hosting_api_text($row->title));
  }
  return array(
    'platform' => array('nid' => (int) $platform->nid, 'name' => hosting_api_text($platform->title)),
    'everybody' => !$listed,
    'clients' => $clients,
    'revision' => hosting_api_mark($listed),
    'choices' => $choices,
    'more' => $more,
  );
}

/**
 * Whether a page of the panel opens for this person.
 *
 * Asked of the menu, as the page itself is, so that what a module closes there
 * is closed here. On a hosted panel BOA closes some pages to everybody before
 * Drupal is asked, by their address, which is another one here: those to change
 * or delete the first records, the client "admin" among them.
 */
function hosting_api_page_is_open($path) {
  $parts = explode('/', $path) + array('', '', '');
  if ($parts[0] === 'node' && in_array($parts[1], array('1', '2', '4', '5', '7', '8', '10'), TRUE) && in_array($parts[2], array('edit', 'delete'), TRUE) && hosting_api_panel_is_hosted()) {
    return FALSE;
  }
  $page = menu_get_item($path);
  // Some of them say why not, to a person on a page.
  drupal_get_messages();
  return $page && $page['access'];
}

/**
 * Whether BOA hosts this panel for a customer, by the setting it makes or, where
 * it makes none yet, by the name it goes by.
 */
function hosting_api_panel_is_hosted() {
  $host = isset($_SERVER['HTTP_HOST']) ? $_SERVER['HTTP_HOST'] : '';
  return variable_get('hosting_panel_hosted', FALSE) || preg_match('/\.(?:host8|boa|aegir|o8)\.(?:biz|io|cc)\.?(?::[0-9]+)?$/i', $host);
}

/**
 * A mark of some values, with a key the caller does not have.
 */
function hosting_api_mark($values) {
  return substr(hash_hmac('sha256', json_encode($values), drupal_get_private_key()), 0, 32);
}

/**
 * Refuses a change of something that has changed since it was read.
 *
 * @param callable $current
 *   Gives it as it is now.
 */
function hosting_api_check_revision($body, $revision, $current) {
  if (!isset($body['revision']) || !is_string($body['revision'])) {
    hosting_api_refuse('invalid', '', array('revision' => 'This field is needed: the revision of what you have read.'));
  }
  if ($body['revision'] !== $revision) {
    hosting_api_refuse('changed', '', array(), $current());
  }
}

/**
 * Refuses what cannot be taken back until its name was typed.
 */
function hosting_api_check_confirm($body, $name) {
  if (!isset($body['confirm']) || $body['confirm'] !== $name) {
    hosting_api_refuse('invalid', '', array('confirm' => 'Type its name to confirm: ' . hosting_api_text($name)));
  }
}

/**
 * How many rows one page of a list has: 50, or 100 for who asks for them.
 */
function hosting_api_row_limit($sent) {
  if (!isset($sent['rows'])) {
    return HOSTING_API_ROWS;
  }
  if (!in_array($sent['rows'], array('50', '100'), TRUE)) {
    hosting_api_refuse('bad_request', 'The field rows takes 50 or 100.');
  }
  return (int) $sent['rows'];
}

/**
 * Reads one page of a list in the order of its names.
 *
 * The bookmark holds the name and the number of the last row, so the list goes
 * on in the right place also when that row is gone meanwhile.
 *
 * @param int|null $limit
 *   How many rows a page has where the caller has no say in it.
 *
 * @return array
 *   The rows, and the bookmark of the next page or NULL.
 */
function hosting_api_page_by_name($query, $sent, $name, $number, $limit = NULL) {
  $limit = $limit === NULL ? hosting_api_row_limit($sent) : $limit;
  if (isset($sent['after'])) {
    $mark = array();
    if (!preg_match('/^([1-9][0-9]{0,9})-(.{0,255})$/Dsu', $sent['after'], $mark)) {
      hosting_api_refuse('bad_request', 'The field after takes the value of "next" from the answer before.');
    }
    $query->condition(db_or()
      ->condition($name, $mark[2], '>')
      ->condition(db_and()->condition($name, $mark[2])->condition($number, $mark[1], '>')));
  }
  $rows = $query->orderBy($name)->orderBy($number)->range(0, $limit + 1)->execute()->fetchAll();
  $next = hosting_api_cut($rows, $limit);
  if (!$next) {
    return array($rows, NULL);
  }
  // The columns without the table before them.
  $name = substr(strrchr($name, '.'), 1);
  $number = substr(strrchr($number, '.'), 1);
  return array($rows, $next->$number . '-' . hosting_api_text($next->$name));
}

/**
 * Builds a form for this person and gives its controls. Nothing is sent.
 *
 * The steps of drupal_form_submit() up to where it would validate.
 */
function hosting_api_form_look($form_id, $args) {
  module_load_include('inc', 'node', 'node.pages');
  module_load_include('inc', 'user', 'user.pages');
  $state = array('programmed' => TRUE, 'programmed_bypass_access_check' => FALSE, 'values' => array(), 'input' => array(), 'user_pass_reset' => FALSE) + form_state_defaults();
  $state['build_info']['args'] = $args;
  $form = drupal_retrieve_form($form_id, $state);
  drupal_prepare_form($form_id, $form, $state);
  $controls = hosting_api_form_controls(form_builder($form_id, $form, $state));
  // A look at the form is no submit: nothing is left behind of it.
  form_clear_error();
  drupal_get_messages();
  return $controls;
}

/**
 * The controls of a built form that take a value from this person.
 *
 * Keyed by the name form_set_error() knows them by. One that is closed to the
 * person, or shows a value nobody can change, is not among them.
 */
function hosting_api_form_controls($form) {
  $types = array('textfield', 'select', 'radios', 'checkbox', 'checkboxes', 'machine_name', 'password_confirm');
  $controls = array();
  $open = array($form);
  while ($open) {
    $element = array_pop($open);
    foreach (element_children($element) as $key) {
      $child = $element[$key];
      if ((isset($child['#access']) && !$child['#access']) || !empty($child['#disabled'])) {
        continue;
      }
      if (isset($child['#type']) && in_array($child['#type'], $types)) {
        $controls[implode('][', $child['#parents'])] = $child;
      }
      else {
        $open[] = $child;
      }
    }
  }
  return $controls;
}

/**
 * The fields a form's open controls stand for, as the interface describes them.
 */
function hosting_api_form_offer($fields, $controls) {
  $offer = array();
  foreach ($fields as $name => $field) {
    if (!isset($controls[$field[0]])) {
      continue;
    }
    $control = $controls[$field[0]];
    $facts = array(
      'name' => $name,
      'kind' => $field[1],
      'label' => isset($field['label']) ? $field['label'] : (isset($control['#title']) ? hosting_api_form_words($control['#title']) : ''),
      'help' => isset($control['#description']) ? hosting_api_form_words($control['#description']) : '',
      'required' => !empty($control['#required']),
    );
    if ($field[1] === 'secret') {
      $facts['is_set'] = FALSE;
    }
    elseif ($field[1] === 'yes') {
      $facts['value'] = !empty($control['#value']);
    }
    elseif ($field[1] === 'ticks') {
      $facts += array('value' => array(), 'choices' => array());
    }
    elseif ($field[1] === 'choice') {
      // Each by the interface's own word, or by its number.
      $words = isset($field['words']) ? array_flip($field['words']) : NULL;
      $facts += array('value' => NULL, 'choices' => array());
      foreach ($control['#options'] as $option => $label) {
        if ($words !== NULL && !isset($words[$option])) {
          continue;
        }
        $value = $words === NULL ? (int) $option : $words[$option];
        // The label alone, without the help some have below it.
        $facts['choices'][] = array('value' => $value, 'label' => hosting_api_form_words(preg_replace('@<div\b.*$@s', '', $label)));
        if ((string) $control['#value'] === (string) $option) {
          $facts['value'] = $value;
        }
      }
    }
    elseif (!empty($field['address'])) {
      $address = hosting_api_address($control['#value']);
      $facts += array('value' => $address['value'], 'is_set' => $address['value'] !== NULL || $address['hidden']);
    }
    else {
      $facts['value'] = strlen((string) $control['#value']) ? hosting_api_text($control['#value']) : NULL;
    }
    $offer[] = $facts;
  }
  return $offer;
}

/**
 * An address as it may be told: not one with a login in it, nor one with
 * anything behind a question mark, where tokens stand.
 *
 * @return array
 *   - value: the address, or NULL.
 *   - hidden: whether there is one that is not told.
 */
function hosting_api_address($address) {
  $address = (string) $address;
  // "git@host:project" names a user everybody has, and no password.
  $plain = strpos($address, '?') === FALSE && (strpos($address, '@') === FALSE || preg_match('#^(ssh://)?[\w.-]+@[^@]*$#D', $address));
  return array('value' => $address !== '' && $plain ? hosting_api_text($address) : NULL, 'hidden' => $address !== '' && !$plain);
}

/**
 * A text of a form, plain and in one line.
 */
function hosting_api_form_words($text) {
  return trim(preg_replace('/\s+/', ' ', hosting_api_plain($text)));
}

/**
 * What was sent for a form, checked for its kind alone.
 */
function hosting_api_form_sent($sent, $fields) {
  $wrong = array();
  foreach ($sent as $name => $value) {
    switch ($fields[$name][1]) {
      case 'yes':
        $right = is_bool($value);
        $say = 'This has to be true or false.';
        break;

      case 'number':
        $right = is_int($value) && $value > 0;
        $say = 'This has to be a number.';
        break;

      case 'ticks':
        $right = is_array($value) && array_values($value) === $value && array_filter($value, 'is_int') === $value;
        $say = 'This has to be a list of numbers.';
        break;

      case 'choice':
        $words = isset($fields[$name]['words']) ? $fields[$name]['words'] : NULL;
        $right = $words === NULL ? is_int($value) && $value > 0 : is_string($value) && isset($words[$value]);
        $say = $words === NULL ? 'This has to be a number.' : 'This has to be one of these words: ' . implode(', ', array_keys($words)) . '.';
        break;

      case 'secret':
        $right = is_string($value) && trim($value) !== '';
        $say = 'This has to be a text that is not empty.';
        break;

      default:
        $right = is_string($value);
        $say = 'This has to be a text.';
    }
    if (!$right) {
      $wrong[$name] = $say;
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  return $sent;
}

/**
 * What was sent, as the form's own submit would send it.
 */
function hosting_api_form_values($sent, $fields) {
  $values = array();
  foreach ($sent as $name => $value) {
    switch ($fields[$name][1]) {
      case 'yes':
        // Any text ticks a box, "0" as well; a pair of buttons wants its "0".
        $value = $value ? '1' : (isset($fields[$name]['no']) ? $fields[$name]['no'] : NULL);
        break;

      case 'ticks':
        // Drupal takes the values for the boxes that are ticked, not the keys.
        $value = drupal_map_assoc(array_map('strval', $value));
        break;

      case 'secret':
        $value = array('pass1' => $value, 'pass2' => $value);
        break;

      case 'choice':
        $value = (string) (isset($fields[$name]['words']) ? $fields[$name]['words'][$value] : $value);
        break;

      default:
        $value = (string) $value;
    }
    drupal_array_set_nested_value($values, explode('][', $fields[$name][0]), $value);
  }
  return $values;
}

/**
 * Submits a form as this person, or refuses with what it says.
 *
 * @param array $values
 *   What the form gets, by its own names.
 * @param string $op
 *   The words on the button that is pressed.
 * @param array $sent
 *   What the caller sent, by the interface's names.
 * @param callable $is_taken
 *   Told the messages by field, whether they all are about a name that
 *   something else has.
 *
 * @return array
 *   The form's state after its submit.
 */
function hosting_api_form_submit($form_id, $args, $values, $op, $sent, $fields, $is_taken = NULL) {
  module_load_include('inc', 'node', 'node.pages');
  module_load_include('inc', 'user', 'user.pages');
  $state = array(
    'values' => $values + array('op' => $op),
    'programmed_bypass_access_check' => FALSE,
    // This is no visit from a one-time link, which would need no password.
    'user_pass_reset' => FALSE,
    'build_info' => array('args' => $args),
  );
  drupal_form_submit($form_id, $state);

  // Drupal drops a value for a control that is not there or not open, without
  // a word. Judged by the very form that was submitted: whatever it did is
  // taken back when the call is refused.
  $controls = hosting_api_form_controls(isset($state['complete form']) ? $state['complete form'] : array());
  $closed = array();
  foreach (array_keys($sent) as $name) {
    if (!isset($controls[$fields[$name][0]])) {
      $closed[$name] = 'You may not set this here.';
    }
  }
  if ($closed) {
    hosting_api_refuse('field_not_allowed', '', $closed);
  }
  $errors = form_get_errors();
  if (!$errors) {
    return $state;
  }
  $names = array('email_confirm' => 'mail');
  foreach ($fields as $name => $field) {
    foreach (array_merge(array($field[0]), isset($field['also']) ? $field['also'] : array()) as $control) {
      $names[$control] = $name;
    }
  }
  $said = array();
  foreach ($errors as $control => $text) {
    $text = hosting_api_form_words($text);
    // A part of a control is named with it.
    $at = explode('][', $control);
    $name = isset($names[$control]) ? $names[$control] : (isset($names[$at[0]]) ? $names[$at[0]] : implode('.', $at));
    if ($text !== '' && !isset($said[$name])) {
      $said[$name] = $text;
    }
  }
  if (!$said) {
    throw new Exception('The form ' . $form_id . ' refused and gave no reason.');
  }
  hosting_api_refuse($is_taken && $is_taken($said) ? 'name_taken' : 'invalid', '', $said);
}

/**
 * What a form warned of while it did its work.
 */
function hosting_api_form_warnings() {
  $warnings = array();
  foreach (drupal_get_messages() as $kind => $messages) {
    if ($kind !== 'status') {
      $warnings = array_merge($warnings, array_map('hosting_api_form_words', $messages));
    }
  }
  return $warnings;
}
