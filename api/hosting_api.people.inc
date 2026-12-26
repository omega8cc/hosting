<?php
/**
 * @file
 * The panel's accounts through the interface: who there is, and what the
 * account's main login may do for its colleagues.
 *
 * All of it goes through the panel's own account forms, submitted as the
 * person who asks. No field here is a role or a permission, for no login, and
 * nothing of user 1 is changed by anybody else.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.client');

/**
 * How long one call goes on giving up a person's records, in seconds.
 */
define('HOSTING_API_REASSIGN_TIME', 10);

/**
 * The most people of one call that blocks or unblocks several.
 */
define('HOSTING_API_PEOPLE', 100);

/**
 * What a caller may send for an account, and where the account form has it.
 *
 * In the form of hosting_api_client_fields().
 */
function hosting_api_person_fields($new) {
  $fields = array(
    'name' => array('name', 'text'),
    'mail' => array('mail', 'text'),
    'password' => array('pass', 'secret', 'label' => 'Password'),
    'active' => array('status', 'yes', 'no' => '0', 'label' => 'May sign in'),
  );
  return $new ? $fields + array('notify' => array('notify', 'yes')) : $fields;
}

/**
 * GET people: the accounts of the panel, by name.
 */
function hosting_api_person_list($request) {
  hosting_api_person_check_may_list();
  $sent = $request['query'];
  $query = db_select('users', 'u')->condition('u.uid', 0, '<>');
  if (isset($sent['name'])) {
    $query->condition('u.name', '%' . db_like($sent['name']) . '%', 'LIKE');
  }
  if (isset($sent['status'])) {
    if (!in_array($sent['status'], array('active', 'blocked'), TRUE)) {
      hosting_api_refuse('bad_request', 'The field status takes active or blocked.');
    }
    $query->condition('u.status', $sent['status'] === 'active' ? 1 : 0);
  }
  if (isset($sent['role'])) {
    $query->join('users_roles', 'ur', 'ur.uid = u.uid');
    $query->join('role', 'r', 'r.rid = ur.rid');
    $query->condition('r.name', $sent['role']);
  }
  $total = (int) $query->countQuery()->execute()->fetchField();
  $query->fields('u', array('uid', 'name', 'status', 'created', 'access', 'changed'));
  list($rows, $next) = hosting_api_page_by_name($query, $sent, 'u.name', 'u.uid');
  return array('people' => hosting_api_person_rows($rows), 'next' => $next, 'total' => $total);
}

/**
 * GET people/<uid>: one account, and what this person may do with it.
 */
function hosting_api_person_read($request) {
  return array('person' => hosting_api_person_facts(hosting_api_person($request['args'][0])));
}

/**
 * GET options/person: what the form for a new account asks.
 */
function hosting_api_person_options($request) {
  hosting_api_person_check_may_create();
  return array('fields' => hosting_api_form_offer(hosting_api_person_fields(TRUE), hosting_api_form_look('user_register_form', array())));
}

/**
 * POST people: a new account. It has no role.
 */
function hosting_api_person_create($request) {
  hosting_api_person_check_may_create();
  $state = hosting_api_person_submit('user_register_form', array(), t('Create new account'), $request['body'], hosting_api_person_fields(TRUE));
  if (empty($state['user']->uid)) {
    throw new Exception('The form for a new account saved nothing and gave no reason.');
  }
  $warnings = hosting_api_form_warnings();
  $account = hosting_api_person($state['user']->uid);
  $warnings[] = 'This login has no role, so it sees nothing in the control panel, also when it belongs to a client: only the host of the server gives it a role. A login that works at once comes with a new client that is made with an e-mail address.';
  return array(
    'object' => $account->uid,
    'task' => 0,
    'data' => array('person' => hosting_api_person_facts($account), 'warnings' => $warnings),
  );
}

/**
 * POST people/<uid>: changes the fields that are sent and leaves the others.
 */
function hosting_api_person_edit($request) {
  $account = hosting_api_person($request['args'][0]);
  hosting_api_person_check_may_edit($account);
  $body = $request['body'];
  hosting_api_check_revision($body, hosting_api_person_revision($account), function () use ($account) {
    return hosting_api_person_editable($account);
  });
  unset($body['revision']);
  $account = hosting_api_person_change($account, $body);
  // Before anything else is asked of the panel, which says things as well.
  $warnings = hosting_api_form_warnings();
  return array(
    'object' => $account->uid,
    'task' => 0,
    'data' => array('person' => hosting_api_person_facts($account), 'warnings' => $warnings),
  );
}

/**
 * POST people/tasks: blocks or unblocks several accounts.
 *
 * As on the panel's list, one that is protected or closed to this person is
 * left out and the others are done.
 */
function hosting_api_person_several($request) {
  hosting_api_person_check_may_list();
  $body = $request['body'];
  $wrong = array();
  if (!isset($body['type']) || !in_array($body['type'], array('block', 'unblock'), TRUE)) {
    $wrong['type'] = 'This has to be one of these words: block, unblock.';
  }
  $uids = isset($body['people']) ? $body['people'] : NULL;
  if (!is_array($uids) || !$uids || array_values($uids) !== $uids || array_filter($uids, 'is_int') !== $uids) {
    $wrong['people'] = 'This has to be a list of numbers.';
  }
  elseif (count($uids) > HOSTING_API_PEOPLE) {
    $wrong['people'] = 'At most ' . HOSTING_API_PEOPLE . ' at once.';
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  $active = $body['type'] === 'unblock';
  $done = 0;
  $left_out = array();
  $warnings = array();
  foreach (array_unique($uids) as $uid) {
    // A change that person makes at this moment would write the old state back.
    // The lock is let go at the end of the request, after everything is saved.
    $free = $uid > 0 && hosting_api_try_lock('hosting_api:account:' . $uid);
    $account = $uid > 0 ? user_load($uid, TRUE) : FALSE;
    $why = hosting_api_person_several_refusal($account, $active);
    if ($why === '' && !$free) {
      $why = 'Something else is being changed about this login at the moment.';
    }
    if ($why !== '') {
      $left_out[] = array('person' => array('uid' => $uid, 'name' => $account ? hosting_api_text($account->name) : NULL), 'why' => $why);
      continue;
    }
    // What the panel's list does: its form knows only the people of its page.
    call_user_func($active ? 'user_user_operations_unblock' : 'user_user_operations_block', array($uid));
    $warnings = array_merge($warnings, hosting_api_form_warnings());
    if (!$active) {
      hosting_api_person_end_sessions($uid);
    }
    $done++;
  }
  return array('object' => 0, 'task' => 0, 'data' => array('done' => $done, 'left_out' => $left_out, 'warnings' => array_values(array_unique($warnings))));
}

/**
 * Why the panel's list would leave an account out, or '' when it would not.
 */
function hosting_api_person_several_refusal($account, $active) {
  if (!$account) {
    return 'There is no such person.';
  }
  if ($account->uid == $GLOBALS['user']->uid) {
    return 'This is your own login.';
  }
  if ($account->uid == 1) {
    return 'This login is the host\'s own.';
  }
  if ((bool) $account->status === $active) {
    return $active ? 'This login is active already.' : 'This login is blocked already.';
  }
  $controls = hosting_api_form_look('user_profile_form', array(clone $account));
  return isset($controls['status']) ? '' : 'This login is protected from that.';
}

/**
 * POST people/<uid>/cancel: blocks a login for good, or removes it.
 *
 * Only by the ways that leave alone what the person made. To remove a login
 * its records are given up one by one, sites, platforms, clients and tasks: of
 * many this call does what it can in its time and says how many are left, and
 * the same call again goes on.
 */
function hosting_api_person_cancel($request) {
  $account = hosting_api_person($request['args'][0]);
  $ways = hosting_api_person_ways($account);
  if (!$ways) {
    hosting_api_refuse('not_allowed');
  }
  $way = isset($request['body']['way']) ? $request['body']['way'] : NULL;
  if (!is_string($way) || !isset($ways[$way])) {
    hosting_api_refuse('invalid', '', array('way' => 'This has to be one of these words: ' . implode(', ', array_keys($ways)) . '.'));
  }
  hosting_api_check_confirm($request['body'], $account->name);
  $own = $account->uid == $GLOBALS['user']->uid;
  if ($way === 'delete' && !$own) {
    hosting_api_person_check_no_task($account);
    $left = hosting_api_person_give_up($account);
    if ($left) {
      drupal_get_messages();
      return array(
        'object' => $account->uid,
        'task' => 0,
        'data' => array('result' => 'going_on', 'left' => $left),
      );
    }
  }
  module_load_include('inc', 'user', 'user.pages');
  hosting_api_form_submit('user_cancel_confirm_form', array(clone $account), array('user_cancel_method' => $ways[$way]['method']), t('Cancel account'), array(), array());
  $warnings = hosting_api_form_warnings();
  $after = user_load($account->uid, TRUE);
  if ($own) {
    // The form changes nothing yet and sends the person a link instead.
    $result = 'mail_sent';
  }
  else {
    hosting_api_person_end_sessions($account->uid);
    $result = $way === 'delete' ? 'deleted' : 'blocked';
    if ($way === 'delete' ? (bool) $after : (!$after || $after->status)) {
      throw new Exception('The form to cancel an account left it as it was and gave no reason.');
    }
  }
  return array(
    'object' => $account->uid,
    'task' => 0,
    'data' => array(
      'result' => $result,
      'left' => 0,
      'person' => array('uid' => (int) $account->uid, 'name' => hosting_api_text($account->name)),
      'warnings' => $warnings,
    ),
  );
}

/**
 * POST account/name: another name for the own login.
 *
 * As in the panel's form, which asks for the password for the other two.
 */
function hosting_api_person_own_name($request) {
  $account = $GLOBALS['user'];
  if (!hosting_api_page_is_open('user/' . $account->uid . '/edit')) {
    hosting_api_refuse('not_allowed');
  }
  if (!isset($request['body']['name'])) {
    hosting_api_refuse('invalid', '', array('name' => 'This field is needed.'));
  }
  $before = $account->name;
  $account = hosting_api_person_change($account, $request['body']);
  $warnings = hosting_api_form_warnings();
  if (preg_match('/\.ftp$/D', $before) && $account->name !== $before) {
    $warnings[] = 'This changes the login of the control panel alone. The login for the shell and for files stays ' . hosting_api_text($before) . '.';
  }
  return array(
    'object' => $account->uid,
    'task' => 0,
    'data' => array('changed' => 'name', 'name' => hosting_api_text($account->name), 'warnings' => $warnings),
  );
}

/**
 * Whether the panel's list of accounts opens for this person.
 */
function hosting_api_person_check_may_list() {
  if (!hosting_api_page_is_open('admin/people')) {
    hosting_api_refuse('not_allowed');
  }
}

/**
 * Whether the form for a new account opens for this person.
 */
function hosting_api_person_check_may_create() {
  if (!hosting_api_page_is_open('admin/people/create')) {
    hosting_api_refuse('not_allowed');
  }
}

/**
 * An account as it is now, of whom this person may open the page.
 */
function hosting_api_person($uid) {
  $account = user_load($uid, TRUE);
  if (!$account || !user_view_access($account)) {
    hosting_api_refuse('not_found');
  }
  return $account;
}

/**
 * Refuses who may not change this account here.
 */
function hosting_api_person_check_may_edit($account) {
  $why = hosting_api_person_edit_refusal($account);
  if ($why !== '') {
    hosting_api_refuse('not_allowed', $why);
  }
}

/**
 * Why this person cannot change an account here, or '' when they can.
 */
function hosting_api_person_edit_refusal($account) {
  if ($account->uid == $GLOBALS['user']->uid) {
    return 'Your own login is changed by the addresses of your account.';
  }
  if ($account->uid == 1) {
    return 'This login is the host\'s own.';
  }
  return hosting_api_page_is_open('user/' . $account->uid . '/edit') ? '' : 'You may not change this login.';
}

/**
 * Submits an account form as this person, or refuses with what it says.
 */
function hosting_api_person_submit($form_id, $args, $op, $body, $fields) {
  module_load_include('inc', 'user', 'user.pages');
  $sent = hosting_api_form_sent($body, $fields);
  if (isset($sent['password']) && drupal_strlen($sent['password']) > 128) {
    // The form lets a longer one through, and its login form then refuses it.
    $say = 'It has to be shorter: 128 characters at most.';
    hosting_api_refuse('invalid', '', array('password' => $say));
  }
  $uid = $args ? $args[0]->uid : 0;
  $is_taken = function ($said) use ($sent, $uid) {
    // As the form asks it.
    return array_keys($said) === array('name') && isset($sent['name'])
      && db_query('SELECT uid FROM {users} WHERE uid <> :uid AND name LIKE :name', array(':uid' => $uid, ':name' => db_like($sent['name'])))->fetchField();
  };
  try {
    return hosting_api_form_submit($form_id, $args, hosting_api_form_values($sent, $fields), $op, $sent, $fields, $is_taken);
  }
  catch (PDOException $e) {
    if (isset($e->errorInfo[0]) && $e->errorInfo[0] == '23000') {
      // Somebody else took it in this moment: the form had found it free.
      hosting_api_refuse('name_taken', '', array('name' => 'This name is taken.'));
    }
    throw $e;
  }
}

/**
 * Changes an account by the panel's form and gives it as it is stored then.
 */
function hosting_api_person_change($account, $body) {
  // A copy: the form writes what was sent into the account it is given.
  hosting_api_person_submit('user_profile_form', array(clone $account), t('Save'), $body, hosting_api_person_fields(FALSE));
  $after = user_load($account->uid, TRUE);
  $wrong = (isset($body['name']) && $after->name !== $body['name'])
    || (isset($body['mail']) && $after->mail !== trim($body['mail']))
    || (isset($body['active']) && (bool) $after->status !== $body['active'])
    || (isset($body['password']) && $after->pass === $account->pass);
  if ($wrong) {
    throw new Exception('The account form left something else than was asked for and gave no reason.');
  }
  if ($after->pass !== $account->pass || !$after->status) {
    hosting_api_person_end_sessions($after->uid);
  }
  return $after;
}

/**
 * Ends somebody's browser sessions with the panel.
 *
 * Drupal does that by itself when an account is blocked, removed or given
 * another password, but not in a request that may not touch its own session.
 * hosting_api_write_once() asks for it again when the change is stored: a
 * sign-in that began meanwhile has read the account as it was before.
 */
function hosting_api_person_end_sessions($uid) {
  $ended = &drupal_static(__FUNCTION__, array());
  $ended[$uid] = $uid;
  drupal_save_session(TRUE);
  drupal_session_destroy_uid($uid);
  drupal_save_session(FALSE);
}

/**
 * The rows of some accounts, as a list shows them.
 */
function hosting_api_person_rows($accounts) {
  $all = user_access('administer users');
  $uids = array();
  foreach ($accounts as $account) {
    $uids[] = (int) $account->uid;
  }
  $roles = array_fill_keys($uids, array());
  $clients = array_fill_keys($uids, array());
  if ($uids) {
    foreach (db_query('SELECT ur.uid, r.name FROM {users_roles} ur INNER JOIN {role} r ON r.rid = ur.rid WHERE ur.uid IN (:uids) ORDER BY r.name', array(':uids' => $uids)) as $row) {
      $roles[$row->uid][] = hosting_api_text($row->name);
    }
    $query = db_select('node', 'n');
    $query->join('hosting_client_user', 'h', 'h.client = n.nid');
    $rows = $query->distinct()
      ->fields('h', array('user'))
      ->fields('n', array('nid', 'title'))
      ->condition('n.type', 'client')
      ->condition('h.user', $uids, 'IN')
      ->orderBy('n.title')
      ->addTag('node_access')
      ->execute();
    foreach ($rows as $row) {
      $clients[$row->user][] = array('nid' => (int) $row->nid, 'name' => hosting_api_text($row->title));
    }
  }
  $people = array();
  foreach ($accounts as $account) {
    $people[] = array(
      'uid' => (int) $account->uid,
      'name' => hosting_api_text($account->name),
      'active' => (bool) $account->status,
      // The panel shows these two in its list of accounts alone.
      'roles' => $all ? $roles[$account->uid] : NULL,
      'last_access' => $all ? hosting_api_time($account->access) : NULL,
      'clients' => $clients[$account->uid],
      'created' => (int) $account->created,
    );
  }
  return $people;
}

/**
 * What the interface says about an account to who may open its page.
 */
function hosting_api_person_facts($account) {
  $rows = hosting_api_person_rows(array($account));
  $ways = array();
  foreach (hosting_api_person_ways($account) as $way => $facts) {
    $ways[] = array('way' => $way, 'label' => $facts['label'], 'text' => $facts['text']);
  }
  return $rows[0] + array(
    'edit' => hosting_api_person_edit_refusal($account) === '' ? hosting_api_person_editable($account) : NULL,
    'cancel' => $ways ? array('ways' => $ways) : NULL,
  );
}

/**
 * What a person may change of an account, with the revision an edit sends back.
 */
function hosting_api_person_editable($account) {
  $offer = hosting_api_form_offer(hosting_api_person_fields(FALSE), hosting_api_form_look('user_profile_form', array(clone $account)));
  foreach ($offer as $i => $field) {
    if ($field['name'] === 'password') {
      $offer[$i]['is_set'] = (string) $account->pass !== '';
    }
  }
  return array('revision' => hosting_api_person_revision($account), 'fields' => $offer);
}

/**
 * A mark of everything an edit can change: it differs when any of it does.
 */
function hosting_api_person_revision($account) {
  return hosting_api_mark(array((string) $account->name, (string) $account->mail, (int) $account->status, (string) $account->pass));
}

/**
 * The ways this person may cancel an account, keyed by the interface's word.
 *
 * Drupal has two more. They delete or hide every record the person is the
 * author of, live sites among them, and are offered here to nobody.
 */
function hosting_api_person_ways($account) {
  if ($account->uid == 1 || !hosting_api_page_is_open('user/' . $account->uid . '/cancel')) {
    return array();
  }
  module_load_include('inc', 'user', 'user.pages');
  $ways = array(
    'block' => array(
      'method' => 'user_cancel_block',
      'label' => 'Block the login and keep everything',
      'text' => 'Nobody can sign in with it any more. Everything it made stays as it is. It is taken off its clients: unblocked later, it sees nothing until it is added to one again.',
    ),
    'delete' => array(
      'method' => 'user_cancel_reassign',
      'label' => 'Remove the login and keep everything it made',
      'text' => 'The login is gone and cannot be brought back. The sites, platforms and clients it made stay and belong to nobody in particular; each of these sites and platforms is verified once more.',
    ),
  );
  $offered = user_cancel_methods();
  foreach ($ways as $way => $facts) {
    if (!isset($offered[$facts['method']])) {
      unset($ways[$way]);
    }
  }
  return $ways;
}

/**
 * Refuses while a task works on something the person made.
 *
 * Giving a record up saves its whole row, its status included, and so does the
 * task at its end.
 */
function hosting_api_person_check_no_task($account) {
  $running = db_query('SELECT t.nid FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid LEFT JOIN {node} o ON o.nid = t.rid WHERE t.task_status = :running AND (n.uid = :uid OR o.uid = :uid2)', array(
    ':running' => HOSTING_TASK_PROCESSING,
    ':uid' => $account->uid,
    ':uid2' => $account->uid,
  ))->fetchField();
  if ($running) {
    hosting_api_refuse('task_running', 'A task is running that this person started, or on something this person made.');
  }
}

/**
 * Takes a person's name off the records they made, as Drupal's form does.
 *
 * The form saves them all in one go here, where a page would do it in parts.
 *
 * @return int
 *   How many are left when the time is up.
 */
function hosting_api_person_give_up($account) {
  module_load_include('inc', 'node', 'node.admin');
  $end = microtime(TRUE) + HOSTING_API_REASSIGN_TIME;
  $nids = db_query('SELECT nid FROM {node} WHERE uid = :uid ORDER BY nid', array(':uid' => $account->uid))->fetchCol();
  foreach ($nids as $i => $nid) {
    if (microtime(TRUE) >= $end) {
      return count($nids) - $i;
    }
    _node_mass_update_helper($nid, array('uid' => 0));
  }
  return 0;
}
